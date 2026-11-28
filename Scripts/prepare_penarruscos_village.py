"""Fit La Hermida roof volumes and LiDAR-height trees to the published Deva scene.

Run with .venv-geography/bin/python Scripts/prepare_penarruscos_village.py.
The adjacent manifest records the exact free input downloads and route footprint.
"""
from collections import Counter
from hashlib import sha1, sha256
import json
import math
import warnings

import numpy as np
import rasterio
from rasterio.enums import Resampling
from rasterio.errors import NotGeoreferencedWarning
from rasterio.warp import reproject, transform
from rasterio.transform import from_bounds

from prepare_geography import ROOT
from prepare_socueva import photo_samples, sample_surface
from prepare_valdeon import crown_mask, photo_extent
from prepare_vegetation import box_mean, write_text_atomically
from read_btn_buildings import BTN_CREDIT, read_tile, signed_area

OUT = ROOT / 'Content/Geography'
SAVED = ROOT / 'Saved/Geography/Penarruscos'
MANIFEST = ROOT / 'Scripts/penarruscos_village_sources.json'

TREE_ASSET = '/Game/Scans/Vegetation/SM_TreeSmall02.SM_TreeSmall02'
TREE_HEIGHT_M = 4.556740965694189
TREE_RADIUS_M = 3.325
MEASURED_ROOF_HEIGHT = 'Obra derivada de MDSNE 2008-2015 CC-BY 4.0 scne.es'
MEASURED_TREE_HEIGHT = 'Obra derivada de MDSNV 2008-2015 CC-BY 4.0 scne.es'
PHOTO_CREDIT = 'Obra derivada de PNOA 2023 CC-BY 4.0 scne.es'


def document(path):
    data = path.read_bytes()
    return json.loads(data), sha256(data).hexdigest()


def write_json(path, data):
    text=json.dumps(data,ensure_ascii=False,separators=(',',':'),allow_nan=False)+'\n'
    if not path.exists() or path.read_text()!=text:
        write_text_atomically(path,text)


def cross2(x,y):
    return x[...,0]*y[...,1]-x[...,1]*y[...,0]


def contains(ring, x, y):
    inside=np.zeros(np.shape(x),bool)
    for (ax,ay),(bx,by) in zip(ring,np.roll(ring,-1,axis=0)):
        if abs(by-ay)>1e-12:
            inside^=((ay>y)!=(by>y))&(x<(bx-ax)*(y-ay)/(by-ay)+ax)
    return inside


def distance_from_line(x,y,line,width=None):
    distance=np.full(np.shape(x),np.inf)
    extent=np.zeros(len(line)) if width is None else width
    for (ax,ay),(bx,by),r0,r1 in zip(line,line[1:],extent,extent[1:]):
        dx,dy=bx-ax,by-ay
        n=dx*dx+dy*dy
        fraction=np.clip(((x-ax)*dx+(y-ay)*dy)/n,0,1) if n>1e-12 else 0
        offset=np.hypot(x-ax-dx*fraction,y-ay-dy*fraction)
        distance=np.minimum(distance,offset-r0-(r1-r0)*fraction)
    return distance


def distance_to_building(ring,x,y):
    return np.where(contains(ring,x,y),0.0,distance_from_line(x,y,np.r_[ring,ring[:1]]))


def clean_ring(ring):
    keep=np.linalg.norm(ring-np.roll(ring,1,axis=0),axis=1)>.017
    ring=ring[keep]
    angle=np.abs(cross2(ring-np.roll(ring,1,axis=0),np.roll(ring,-1,axis=0)-ring))
    ring=ring[angle>2e-5]
    return ring if signed_area(ring)>0 else ring[::-1]


def triangulate(ring):
    remaining=list(range(len(ring)))
    triangles=[]
    while len(remaining)>3:
        for i,a in enumerate(remaining):
            b,c=remaining[i-1],remaining[(i+1)%len(remaining)]
            before,center,after=ring[[b,a,c]]
            if cross2(center-before,after-center)<.000002:
                continue
            others=ring[[r for r in remaining if r not in (b,a,c)]]
            interior=(cross2(center-before,others-before)>=-.000002) & (cross2(after-center,others-center)>=-.000002) & (cross2(before-after,others-after)>=-.000002)
            if interior.any():
                continue
            triangles.append((b,a,c))
            remaining.remove(a)
            break
        else:
            raise ValueError('BTN roof ring is not a simple polygon')
    triangles.append(tuple(remaining))
    areas=[float(cross2(ring[b]-ring[a],ring[c]-ring[a]))/2 for a,b,c in triangles]
    if min(areas)<=0 or abs(sum(areas)-signed_area(ring))>1e-6:
        raise ValueError('BTN roof triangulation does not preserve its footprint area')
    return triangles


def slice_polygon(poly, axis, ridge, sign):
    distance=(poly@axis-ridge)*sign
    if (distance<=0).all() or (distance>=0).all():
        return poly if (distance>=0).all() else np.empty((0,2))
    result=[]
    for a,b,fa,fb in zip(poly,np.roll(poly,-1,axis=0),distance,np.roll(distance,-1)):
        if fa>=0:
            result.append(a)
        if fa*fb<0:
            result.append(a+(b-a)*(fa/(fa-fb)))
    return np.asarray(result)


def ground_fitted_mesh(ring, eave, ridge_rise, ground):
    side=ring-np.roll(ring,1,axis=0)
    major=side[np.argmax(np.linalg.norm(side,axis=1))]
    across=np.array([-major[1],major[0]])/np.linalg.norm(major)
    width=ring@across
    ridge,width_half=(width.min()+width.max())/2,(width.max()-width.min())/2

    def roof_height(xy):
        return eave+ridge_rise*np.clip(1-np.abs(xy@across-ridge)/width_half,0,1)

    vertices, wall_faces, roof_faces=[],[],[]
    volume=0.0
    footing_high=-np.inf
    for triangle in triangulate(ring):
        part=ring[list(triangle)]
        pieces=(part,) if ridge_rise==0 else tuple(slice_polygon(part,across,ridge,v) for v in (-1,1))
        for piece in pieces:
            if len(piece)<3:
                continue
            heights=roof_height(piece)
            index=len(vertices)
            vertices.extend(np.c_[piece,heights].tolist())
            for i in range(1,len(piece)-1):
                if cross2(piece[i]-piece[0],piece[i+1]-piece[0])<=.000001:
                    continue
                roof_faces.append([index,index+i+1,index+i])
                x0,y0=piece[[0,i,i+1]].mean(axis=0)
                nz=np.mean(heights[[0,i,i+1]])-ground(x0,y0)
                volume+=float(cross2(piece[i]-piece[0],piece[i+1]-piece[0]))*.5*nz

    for a,b in zip(ring,np.roll(ring,-1,axis=0)):
        ray=b-a
        distance=np.linalg.norm(ray)
        subdivisions=np.linspace(0,1,max(2,math.ceil(distance/1.8)+1))
        slope=float(ray@across)
        if ridge_rise>0 and abs(slope)>1e-9:
            seam=(ridge-a@across)/slope
            if 0<seam<1 and np.min(np.abs(subdivisions-seam))*distance>.016:
                subdivisions=np.sort(np.unique(np.r_[subdivisions,seam]))
        xy=a+subdivisions[:,None]*ray
        bases=ground(*xy.T)-.48
        tops=roof_height(xy)
        for i in range(len(xy)-1):
            centre=np.linspace(0,1,9)[:,None]
            tested=xy[i]+centre*(xy[i+1]-xy[i])
            tested_floor=bases[i]+centre[:,0]*(bases[i+1]-bases[i])
            footing_high=max(footing_high,float(np.max(tested_floor-ground(*tested.T))))
            base=len(vertices)
            vertices.extend([[*xy[i],bases[i]],[*xy[i+1],bases[i+1]],[*xy[i+1],tops[i+1]],[*xy[i],tops[i]]])
            wall_faces.extend(([base,base+2,base+1],[base,base+3,base+2]))
    return np.asarray(vertices),wall_faces,roof_faces,roof_height,round(volume,1),footing_high


def checked_source(record):
    path = ROOT / record['path']
    data = path.read_bytes()
    if len(data) != record['byte_count'] or sha256(data).hexdigest() != record['sha256']:
        raise ValueError(f'Unverified La Hermida source input {path}')
    return path


def load_height_layers(xy, sources):
    rasters, grid, bounds={},None,None
    for key in ('vegetation','buildings'):
        entry=sources[key]
        path=checked_source(entry)
        with rasterio.open(path) as raster:
            if (raster.crs.to_epsg(), raster.width, raster.height, raster.res, raster.dtypes[0]) != (3042, 240, 232, (2.5, 2.5), 'int16'):
                raise ValueError(f'Source geometry differs from verified IGN {key} sample')
            if grid is None:
                grid,bounds=raster.transform,raster.bounds
            elif raster.transform!=grid or raster.bounds!=bounds:
                raise ValueError('The two IGN geometry samples must share the same grid')
            rasters[key]=raster.read(1)
    row,col=np.indices(rasters['buildings'].shape)
    east,north=grid*(col+.5,row+.5)
    lon,lat=map(np.asarray,transform('EPSG:3042','EPSG:4326',east.ravel(),north.ravel()))
    x,y=map(lambda a:a.reshape(row.shape),xy(lon,lat))
    return rasters,x,y,bounds


def roof_pixels(ring,photo,extent):
    model_x,model_y=np.meshgrid(np.arange(ring[:,0].min(),ring[:,0].max(),.68),
                               np.arange(ring[:,1].min(),ring[:,1].max(),.68))
    interior=contains(ring,model_x,model_y)
    x,y=model_x[interior],model_y[interior]
    if len(x)<5:
        return x,y,np.empty((3,0))
    return x,y,np.asarray([photo_samples(band,extent,x,y) for band in photo],dtype=float)


def building_volumes(features,xy,ground,photo,extent,x,y,roof,route,river,halfwidth):
    footprints=[]
    measured, contextual=[],[]
    for feature in features:
        ring=clean_ring(np.column_stack(xy(*feature['rings'][0].T)))
        if len(ring)<3 or signed_area(ring)<18:
            continue
        # Select features only in the bounded LiDAR window.
        inside=contains(ring,x,y)
        if inside.any():
            footprints.append(ring)
        samples=inside & (roof>=2)
        if len(feature['rings'])>1 or not inside.any():
            continue
        count=int(samples.sum())
        if count>=2:
            measured.append((count,ring,feature,samples))
        else:
            center=ring.mean(axis=0)
            if -15<center[0]<324 and -44<center[1]<210 and signed_area(ring)>=27:
                contextual.append((0,ring,feature,samples))
    measured.sort(key=lambda line:line[0],reverse=True)
    contextual.sort(key=lambda line:signed_area(line[1])/(1+.004*np.linalg.norm(line[1].mean(axis=0))),reverse=True)
    used=np.zeros(roof.shape,bool)
    finished=[]
    support_offsets=[]
    fitted_context=0
    for count,ring,feature,samples in measured+contextual:
        if count==0 and fitted_context>=22:
            continue
        if (samples&used).sum()>.30*count:
            continue
        samples=samples&~used if count else np.zeros_like(samples)
        if count and samples.sum()<2:
            continue
        count=int(samples.sum())
        center=ring.mean(axis=0)
        probe=np.r_[ring,center[None]]
        river_clear=distance_from_line(*probe.T,river,halfwidth)
        climb_clear=distance_from_line(*probe.T,route)
        if (river_clear.min()<.7 or climb_clear.min()<3.1 or
                contains(ring,*route.T).any() or contains(ring,*river.T).any()):
            continue
        ground_points=ground(*ring.T)
        ox,oy,colors=roof_pixels(ring,photo,extent)
        if not len(ox) or any(np.mean(contains(b[1],ox,oy))>.28 for b in finished):
            continue
        sample_above_ground=roof[samples]
        if count:
            roof_observations=sample_above_ground+ground(x[samples],y[samples])
            median,p90=np.quantile(roof_observations,[.5,.9])
            basis='IGN MDSNE height cells, combined with the fitted terrain'
        else:
            cr,cg,cb=colors
            luminance=.2126*cr+.7152*cg+.0722*cb
            clay=((cr>cg+10)&(cg>cb*.97)&(luminance>59))
            neutral=(np.ptp(colors,axis=0)<34)&(luminance>95)
            green=(cg>cr+7)&(cg>cb*.94)
            if np.mean((clay|neutral)&~green)<.79 or np.ptp(ground_points)>6.5:
                continue
            nearby=sorted((b[0] for b in finished if b[0]['measured_roof_cells']>=3),
                          key=lambda b:np.linalg.norm(center-np.asarray(b['centroid_xy_cm'])/100))[:4]
            if not nearby:
                continue
            typical=float(np.median([b['measured_height_above_ground_p50_p90_m'][0] for b in nearby]))
            above=float(np.clip(typical,.92*np.sqrt(signed_area(ring))*.45,7.75))
            median,p90=np.median(ground_points)+above-.35,np.median(ground_points)+above+.50
            basis='PNOA-visible BTN footprint with height estimated from nearby measured roofs'
        sample_colors=np.median(colors,axis=1)
        apartments=(signed_area(ring)>300 and np.linalg.norm(center-[25,26])<19)
        red,green,blue=sample_colors
        tile=red>1.08*green and red>1.13*blue
        width=np.sqrt(signed_area(ring))
        rise=0.0 if apartments else float(np.clip(.62+1.1*(p90-median),.72,min(2.65,width*.18)))
        target=float(p90-rise)
        eave=max(target,float(np.max(ground_points))+2.2)
        if eave-target>1.8:
            continue
        try:
            vertices,walls,roofs,roof_height,volume,footing=ground_fitted_mesh(ring,eave,rise,ground)
        except ValueError:
            continue
        if volume<=0.0:
            continue
        eave_adjust=float(eave-target)
        material='light_parapet' if apartments else 'clay_tile' if tile else 'weathered_slate'
        walls_rgb=(188,181,171) if apartments else (154,139,120) if tile else (162,155,146)
        roof_color=np.clip(.78*sample_colors+.22*(np.array((204,204,193)) if apartments else np.array((127,104,89))),49,208)
        support_offsets.append(footing)
        raw={
            'id':len(finished)+1, 'role':'apartment_cluster' if apartments else feature['source_kind'],
            'source_tile':feature['tile'], 'footprint_xy_cm':np.round(ring*100,2).tolist(),
            'floor_z_cm':np.round((ground_points-.48)*100,2).tolist(),
            'centroid_xy_cm':np.round(center*100,2).tolist(),'area_m2':round(signed_area(ring),2),
            'measured_roof_cells':count,'measured_height_above_ground_p50_p90_m':np.quantile(sample_above_ground,[.5,.9]).tolist() if count else None,
            'height_basis':basis,
            'eave_z_cm':round(eave*100,2),'ridge_z_cm':round((eave+rise)*100,2),
            'volume_above_terrain_m3':volume,'rise_m':round(rise,3),'eave_lift_for_terrain_m':round(eave_adjust,3),
            'roof_material':material,'roof_srgb':np.round(roof_color).astype(int).tolist(),'wall_srgb':list(walls_rgb),
            'vertices_cm':np.round(vertices*100,2).tolist(), 'wall_triangles':walls,'roof_triangles':roofs,
            'minimum_river_edge_separation_m':round(float(river_clear.min()),3),
            'minimum_route_separation_m':round(float(climb_clear.min()),3),
        }
        used|=samples
        finished.append((raw,ring,roof_height))
        fitted_context+=int(count==0)
    if not any(v[0]['role']=='apartment_cluster' for v in finished):
        raise ValueError('The measured principal white buildings have no retained geometry')
    return finished,footprints,round(max(support_offsets),5)


def tree_blockers(positions,heights,radii,start,target):
    delta=target-start
    dims=np.column_stack((radii,radii,heights*.337))
    centers=positions + np.column_stack((np.zeros((len(heights),2)),heights*.663))
    error=(start-centers)/dims
    line=delta[None]/dims
    amount=np.clip(-np.einsum('ij,ij->i',error,line)/np.einsum('ij,ij->i',line,line),.004,.997)
    return np.sum((error+line*amount[:,None])**2,axis=1)<1.0


def ray_contacts(ground,volumes,start,target,distance_step=.55):
    length=np.linalg.norm(target-start)
    if length<6:
        raise ValueError('The sightline needs a distant terrain target')
    u=np.arange(2.2/length,1-2.3/length,distance_step/length)
    xyz=start+u[:,None]*(target-start)
    clearance=xyz[:,2]-ground(*xyz[:,:2].T)
    roofs=0
    for record,ring,surface in volumes:
        hit=contains(ring,xyz[:,0],xyz[:,1])
        roofs+=bool(np.any(hit & (xyz[:,2]<surface(xyz[:,:2])-.1)))
    return round(float(clearance.min()),3),roofs


def sight_targets(terrain,ground,volumes,route,hints,ref_note):
    position=terrain['origin']['elevation_m']
    last=route[-1].copy()
    last[2]+=1.74
    scenic=np.array((float(hints[0]),float(hints[1]),0.0))
    scenic[2]=ground(*scenic[:2])+1.74
    apartments=next((b for b in volumes if b[0]['role']=='apartment_cluster'))
    roof=apartments[0]['centroid_xy_cm']
    targets={'White apartments':np.array([roof[0]/100,roof[1]/100,apartments[0]['ridge_z_cm']/100+.6])}
    for name in ('El Milar bend','At the village','Upper village'):
        point=np.asarray(ref_note['lookback_water_targets'][name]['target_east_south_orthometric_m'])
        targets[name]=point-np.array((0,0,position-.18))
    target=hints[2].copy()
    targets['Santa Catalina']=np.r_[target,ground(*target)+1]
    survey=[]
    for observer,start in (('authored_finish',last),('shifted_high_shoulder',scenic)):
        for name,target in targets.items():
            space,overlap=ray_contacts(ground,volumes,start,target)
            survey.append((observer,start,name,target,space,overlap))
    # The village roof is a better composition from the upper exposed controls
    # than from the trail behind the final shoulder.
    target=targets['White apartments']
    upper_ids=np.flatnonzero((route[:,2]>=53)&(route[:,2]<74))
    for p in upper_ids:
        eye=route[p]+np.array((0,0,1.74))
        space,overlap=ray_contacts(ground,volumes,eye,target)
        if not overlap and space>2.6:
            survey.append((f'climbing_row_{p}',eye,'White apartments',target,space,overlap))
            break
    return survey


def fit_woodland(veg,x,y,ground,photo_crowns,photo_bounds,all_footprints,route,rock,river,halfwidth,sights):
    terrain=ground(x,y)
    dy,dx=np.gradient(terrain,2.5)
    canopy=photo_samples(photo_crowns,photo_bounds,x,y)
    fit=(veg>=3)&(veg<=24)&(np.hypot(dx,dy)<1.40)&canopy
    adjacent=box_mean((veg>=3)&(veg<=30),1)
    fit&=adjacent>=.55
    px,py,measured=x[fit],y[fit],veg[fit].astype(float)
    cx,cy=np.round(px,4),np.round(py,4)
    pos=np.c_[cx,cy,ground(cx,cy)]
    radii=measured*(TREE_RADIUS_M/TREE_HEIGHT_M)
    path_clear=distance_from_line(cx,cy,route)
    cliff_clear=distance_to_building(rock,cx,cy)
    water_clear=distance_from_line(cx,cy,river,halfwidth)
    roof_clear=np.full(cx.shape,np.inf)
    for ring in all_footprints:
        check=(cx>=ring[:,0].min()-23)&(cx<=ring[:,0].max()+23)&(cy>=ring[:,1].min()-23)&(cy<=ring[:,1].max()+23)
        roof_clear[check]=np.minimum(roof_clear[check],distance_to_building(ring,cx[check],cy[check]))
    keep=(path_clear>radii+4.2)&(cliff_clear>radii*.78+1.5)&(water_clear>np.maximum(4.7,.45*radii))&(roof_clear>radii*.89+1.0)
    view_blocked=np.zeros(cx.shape,bool)
    for _,eye,name,target,ground_clear,building_blocks in sights:
        if ground_clear>=.12 and not building_blocks and name in ('White apartments','El Milar bend','At the village','Santa Catalina'):
            view_blocked|=tree_blockers(pos,measured,radii,eye,target)
    candidates=np.flatnonzero(keep&~view_blocked)
    rng=np.random.default_rng(2248056)
    priorities=(.56+.44*adjacent[fit])*(.75+np.minimum(18,measured)*.034)+rng.uniform(0,.34,len(cx))
    chosen=[]
    for index in candidates[np.argsort(-priorities[candidates],kind='stable')]:
        if chosen:
            nearby=(cx[index]-cx[chosen])**2+(cy[index]-cy[chosen])**2
            spacing=np.maximum(6.8,.37*(measured[index]+measured[chosen]))
            if np.any(nearby<spacing**2):
                continue
        chosen.append(int(index))
        if len(chosen)==890:
            break
    if not chosen:
        raise ValueError('No measured canopy candidates clear the modelled scene')
    idx=np.asarray(chosen)
    trees=[]
    yaw=rng.uniform(0,360,len(idx))
    for i,azimuth in zip(idx,yaw):
        a,b,c=pos[i]*100
        trees.append({'x':round(float(a),2),'y':round(float(b),2),'z':round(float(c),2),
                      'scale':round(float(measured[i]/TREE_HEIGHT_M),6),'yaw':round(float(azimuth),3),
                      'measured_height_cm':int(measured[i])*100,'crown_radius_cm':round(float(radii[i]*100),2)})
    delta=np.asarray([[tree[axis] for axis in 'xyz'] for tree in trees])/100
    accuracy=100*np.abs(delta[:,2]-ground(*delta[:,:2].T))
    if float(accuracy.max())>.0051:
        raise ValueError('A canopy root deviates from the runtime TIN')
    safety={
        'selected':len(idx),'eligible_height_and_ortho_cells':int(len(cx)),
        'rejected_for_route_rock_bank_or_roof':int((~keep).sum()),
        'rejected_to_keep_preview_sightlines':int((keep&view_blocked).sum()),
        'tree_height_p05_p50_p95_m':np.quantile(measured[idx],[.05,.50,.95]).tolist(),
        'maximum_tin_root_error_cm':round(float(accuracy.max()),6),
        'minimum_actual_route_to_crown_gap_m':round(float((path_clear[idx]-radii[idx]).min()),3),
        'minimum_actual_water_to_tree_root_gap_m':round(float(water_clear[idx].min()),3),
        'minimum_tree_root_to_authored_rock_outline_m':round(float(cliff_clear[idx].min()),3),
        'minimum_route_plan_distance_m':round(float(path_clear[idx].min()),3),
        'mesh_height_m':TREE_HEIGHT_M,'mesh_source_radius_m':TREE_RADIUS_M,
    }
    return trees,safety,pos[idx],measured[idx],radii[idx]


def overlay(near,bounds,xy,volumes,trees):
    width,height=960,928
    target=from_bounds(*bounds,width,height)
    with warnings.catch_warnings():
        warnings.simplefilter('ignore',NotGeoreferencedWarning)
        with rasterio.open(ROOT/near['path']) as data:
            pixels=data.read()
    ortho=np.empty((3,height,width),np.uint8)
    source=from_bounds(*near['bounds_crs84_west_south_east_north'],near['width'],near['height'])
    reproject(pixels,ortho,src_crs='EPSG:4326',src_transform=source,dst_crs='EPSG:3042',
              dst_transform=target,resampling=Resampling.bilinear)

    def draw(points,color,radius):
        east,north=map(np.asarray,transform('EPSG:4326','EPSG:3042',*xy(points[:,0],points[:,1])))
        columns,rows=(~target)*(east,north)
        col,row=np.round(columns).astype(int),np.round(rows).astype(int)
        for i in range(-radius,radius+1):
            for j in range(-radius,radius+1):
                if i*i+j*j<=radius*radius:
                    c,r=col+i,row+j
                    keep=(c>=0)&(c<width)&(r>=0)&(r<height)
                    ortho[:,r[keep],c[keep]]=np.array(color)[:,None]
    draw(trees[:,:2],(134,227,167),2)
    for features,ring,surface in volumes:
        points=[]
        for a,b in zip(ring,np.roll(ring,-1,axis=0)):
            step=math.ceil(np.linalg.norm(b-a)*6)+1
            points.extend(a+np.linspace(0,1,step)[:,None]*(b-a))
        tint=(255,219,93) if features['role']=='apartment_cluster' else (234,140,92)
        draw(np.asarray(points),tint,2)
    with warnings.catch_warnings():
        warnings.simplefilter('ignore',NotGeoreferencedWarning)
        with rasterio.open(SAVED/'penarruscos-village-fit.png','w',driver='PNG',
                           width=width,height=height,count=3,dtype='uint8') as image:
            image.write(ortho)


def main():
    SAVED.mkdir(parents=True, exist_ok=True)
    pin, _ = document(MANIFEST)
    terrain_path=ROOT/pin['terrain_path']
    terrain,terrain_hash=document(terrain_path)
    terrain_sha1=sha1(terrain_path.read_bytes()).hexdigest()
    water,water_hash=document(ROOT/pin['channel_path'])
    if (terrain_hash != pin['terrain_sha256'] or terrain_sha1 != pin['terrain_sha1'] or
            water_hash != pin['channel_sha256'] or water['terrain_sha256'] != terrain_hash or
            water['terrain_sha1'] != terrain_sha1):
        raise ValueError('Deva cross sections must be paired with their terrain SHA')
    if terrain['origin']['elevation_m']!=111.095:
        raise ValueError('Unexpected Peñarruscos vertical datum')
    geoxy,lonlat,heightfield=sample_surface(terrain)
    ground=lambda x,y:heightfield(x,y)-111.095
    footprint=pin['authored_footprint']
    route=np.asarray(footprint['route_boot_centres_cm'])/100
    rock=np.asarray(footprint['rock_outline_xy_cm'])/100
    river=np.asarray([r['center_xy_cm'] for r in water['rows']])/100
    banks=np.asarray([r['edges_xy_cm'] for r in water['rows']])/100
    halfwidth=np.linalg.norm(banks-river[:,None,:],axis=-1).max(axis=1)
    manifest,_=document(ROOT/'research/penarruscos-geography.json')
    near=manifest['downloaded_sources'][-1]
    scale,origin=terrain['meters_per_degree'],terrain['origin']
    photo_bounds=photo_extent(near,origin['longitude'],origin['latitude'],scale)
    if sha256((ROOT/near['path']).read_bytes()).hexdigest()!=near['sha256']:
        raise ValueError('The Peñarruscos 2023 PNOA source does not match the manifest')
    with warnings.catch_warnings():
        warnings.simplefilter('ignore',NotGeoreferencedWarning)
        with rasterio.open(ROOT/near['path']) as image:
            photo=image.read(out_shape=(3,2048,2048),resampling=Resampling.average)
    crowns=crown_mask(ROOT/near['path'],near,2048,9)
    sources=pin['sources']['normalized_heights']
    heights,x,y,bounds=load_height_layers(geoxy,sources)
    tiles=pin['sources']['building_tiles']
    buildings=[polygon for tile in tiles for polygon in read_tile(checked_source(tile))]
    volumes,full_footprints,foundation=building_volumes(buildings,geoxy,ground,photo,photo_bounds,x,y,heights['buildings'],route[:,:2],river,halfwidth)
    waypoints=manifest['route_reference']['waypoints']
    high=waypoints['GPX high shoulder waypoint']['local_east_south_m']
    peak_key=next(k for k in waypoints if 'Santa Catalina' in k)
    peak=np.asarray(waypoints[peak_key]['local_east_south_m'])
    hints=(high[0]+2.5,high[1]+.5,peak)
    lookout=sight_targets(terrain,ground,volumes,route,hints,pin)
    trees,tree_fit,pos,tree_h,tree_r=fit_woodland(heights['vegetation'],x,y,ground,crowns,photo_bounds,full_footprints,route[:,:2],rock,river,halfwidth,lookout)
    view=[]
    for observer,start,name,target,ground_clear,roofs in lookout:
        blocked=int(tree_blockers(pos,tree_h,tree_r,start,target).sum())
        heading=target-start
        view.append({'observer':observer,'view':name, 'range_m':round(float(np.linalg.norm(heading)),2),
                     'yaw_pitch_deg':np.round(np.rad2deg([np.arctan2(heading[1],heading[0]),
                                                         np.arctan2(heading[2],np.hypot(*heading[:2]))]),2).tolist(),
                     'ground_clearance_m':ground_clear,'roof_intersections':roofs,'tree_crown_intersections':blocked})
    geometry={
        'schema_version':1,'course':'penarruscos','world_axes':{'x':'east','y':'south','z':'up'},
        'position_units':'centimeters','origin':origin,'source_terrain_sha256':terrain_hash,'source_terrain_sha1':terrain_sha1,
        'deva_channel_sha256':water_hash,'route_rows_sha256':footprint['route_export_sha256'],
        'rock_envelope_sha256':footprint['rock_envelope_export_sha256'],
    }
    detail={
        'schema_version':1,'terrain_file':pin['terrain_path'],'stage':'scene asset preparation',
        'frame':'Unreal centimetres, east/south/up with unchanged 111.095 m datum',
        'source_terrain_sha256':terrain_hash,'deva_channel_sha256':water_hash,
        'route_rows_sha256':geometry['route_rows_sha256'],'rock_envelope_sha256':geometry['rock_envelope_sha256'],
        'verified_course_rows':len(route),
        'sources':{'orthophoto':near,'ign_normalized_heights':sources,'footprint_tiles':tiles},
        'woodland':tree_fit,'building_count':len(volumes),'building_styles':dict(Counter(v[0]['roof_material'] for v in volumes)),
        'measured_buildings':sum(v[0]['measured_roof_cells']>0 for v in volumes),
        'contextual_roof_height_estimates':sum(v[0]['measured_roof_cells']==0 for v in volumes),
        'measured_roof_cells_included':sum(v[0]['measured_roof_cells'] for v in volumes),
        'highest_sampled_wall_footing_relative_to_tin_m':foundation,
        'building_height_cells_assigned_at_most_once':True,
        'draw_order':'Overlay uses amber apartment roofs, warm outlines on other buildings, and pale green tree centres.',
        'sightlines':view,
    }
    # Angle test records the actual chosen volumes and excludes positive claims when ground intervenes.
    if not any(v['observer']=='shifted_high_shoulder' and v['view']=='Santa Catalina' and v['ground_clearance_m']>0
               and v['roof_intersections']==0 and v['tree_crown_intersections']==0 for v in view):
        raise ValueError('The background Santa Catalina control view is blocked')
    overlay(near,bounds,lonlat,volumes,pos)
    write_json(OUT/'penarruscos_trees.json',geometry|{'yaw_units':'degrees','mesh_asset':TREE_ASSET,'count':len(trees),
               'attribution':[MEASURED_TREE_HEIGHT,PHOTO_CREDIT],'trees':trees})
    write_json(OUT/'penarruscos_village.json',geometry|{'triangle_winding':'Clockwise facing outward in Unreal',
               'attribution':[BTN_CREDIT,MEASURED_ROOF_HEIGHT,PHOTO_CREDIT],
               'buildings':[v[0] for v in volumes]})
    paths=(OUT/'penarruscos_trees.json',OUT/'penarruscos_village.json',SAVED/'penarruscos-village-fit.png')
    detail['outputs']=[{'file':str(path.relative_to(ROOT)),'sha256':sha256(path.read_bytes()).hexdigest(),
                        'byte_count':path.stat().st_size} for path in paths]
    write_json(SAVED/'production-village-verification.json',detail)
    print(json.dumps({k:detail[k] for k in ('woodland','building_count','measured_buildings','contextual_roof_height_estimates',
                                          'building_styles','sightlines','outputs')},indent=2))

if __name__=='__main__':
    main()
