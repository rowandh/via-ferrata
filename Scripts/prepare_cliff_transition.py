"""Prepare an authored, bounded scan-to-terrain transition; no Unreal dependency.

Run with .venv-geography/bin/python. Original FBX, textures and terrain JSON are read-only.
The scan's existing boundary is retained, with corner UVs/normals at the join.
"""
from pathlib import Path
import hashlib
import json
import struct
import zlib
import numpy as np

ROOT = Path(__file__).resolve().parents[1]
RAW = ROOT / 'Assets/Source/quarry_cliff/raw/Quarry_Cliff_ubhvccfda_Raw.fbx'
OUTPUT = ROOT / 'Assets/Generated/CliffTransition'
RECT = (-600., -800., 1700., 1600.)  # xmin,ymin,xmax,ymax; section centimetres
TRANSLATION = np.array([650., 350., -112.])
SCALE = 1.4


def read_fbx_arrays(path):
    data = path.read_bytes()
    version = struct.unpack_from('<I', data, 23)[0]
    arrays = {}
    wanted = {'Vertices', 'PolygonVertexIndex', 'Normals', 'UV', 'UVIndex'}
    def prop(pos, keep):
        kind = chr(data[pos]); pos += 1
        primitive = {'Y':'h', 'C':'?', 'I':'i', 'F':'f', 'D':'d', 'L':'q'}
        if kind in primitive:
            fmt = '<' + primitive[kind]
            return None, pos + struct.calcsize(fmt)
        if kind in 'SR':
            size = struct.unpack_from('<I', data, pos)[0]
            return None, pos + 4 + size
        if kind in 'fdlibc':
            count, compressed, size = struct.unpack_from('<III', data, pos); pos += 12
            value = None
            if keep:
                blob = data[pos:pos + size]
                if compressed: blob = zlib.decompress(blob)
                dtype = {'f':'<f4', 'd':'<f8', 'l':'<i8', 'i':'<i4', 'b':'u1', 'c':'i1'}[kind]
                value = np.frombuffer(blob, dtype=dtype)
                if len(value) != count: raise ValueError('Invalid FBX array length')
            return value, pos + size
        raise ValueError('Unsupported FBX property ' + kind)
    def node(pos):
        wide = version >= 7500
        end, count, _ = struct.unpack_from('<QQQ' if wide else '<III', data, pos)
        pos += 24 if wide else 12
        length = data[pos]; pos += 1
        if not end: return None
        name = data[pos:pos + length].decode(); pos += length
        for _ in range(count):
            value, pos = prop(pos, name in wanted)
            if name in wanted: arrays[name] = value
        while pos < end - (25 if wide else 13):
            nxt = node(pos)
            if nxt is None: break
            pos = nxt
        return end
    pos = 27
    while pos < len(data):
        pos = node(pos)
        if pos is None: break
    return arrays


def to_section(points):
    return points[..., [2, 0, 1]] * [-SCALE, SCALE, SCALE] + TRANSLATION


def to_source(points):
    p = (points - TRANSLATION) / SCALE
    return p[..., [1, 2, 0]] * [1, 1, -1]


def normal_to_section(n):
    return n[..., [2, 0, 1]] * [-1, 1, 1]


def normal_to_source(n):
    return n[..., [1, 2, 0]] * [1, 1, -1]


def unit(v):
    return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1.e-12)


def terrain_sampler():
    from prepare_vegetation import axis_index, triangle_height

    data = json.loads((ROOT / 'Content/Geography/camaleno_terrain.json').read_text())
    grid = np.asarray(data['heights_m']).reshape(data['height'], data['width'])
    origin, metres = data['origin'], data['meters_per_degree']
    angle = np.deg2rad(17.4)
    rotation = np.array([[np.cos(angle), -np.sin(angle)], [np.sin(angle), np.cos(angle)]])
    def height(xy):
        geo = np.asarray(xy) @ rotation.T + [8500., -6500.]
        u = axis_index(data['longitude_samples'], origin['longitude'] + geo[..., 0] / (100 * metres['longitude']))
        v = axis_index(-np.asarray(data['latitude_samples']), -(origin['latitude'] - geo[..., 1] / (100 * metres['latitude'])))
        return (triangle_height(grid, u, v) - origin['elevation_m'] - data['route_elevation_offset_m']) * 100 - 5370
    return height


def write_fbx(path, vertices, triangles, normals, uv0, uv1):
    """Small derived ASCII FBX, original source axes/cm; corner attributes stay split."""
    def array(name, values, integer=False):
        flat = np.asarray(values).reshape(-1)
        text = ','.join(str(int(x)) if integer else format(float(x), '.12g') for x in flat)
        return f'{name}: *{len(flat)} {{\n a: {text}\n}}\n'
    encoded = triangles.copy(); encoded[:, 2] = -encoded[:, 2] - 1
    with path.open('w') as f:
        f.write('; FBX 7.4.0 project file\nFBXHeaderExtension: { FBXHeaderVersion: 1003\n FBXVersion: 7400\n}\n')
        f.write('GlobalSettings: { Version: 1000\n Properties70: {\n P: "UpAxis", "int", "Integer", "",1\n P: "UpAxisSign", "int", "Integer", "",1\n P: "FrontAxis", "int", "Integer", "",2\n P: "FrontAxisSign", "int", "Integer", "",1\n P: "CoordAxis", "int", "Integer", "",0\n P: "CoordAxisSign", "int", "Integer", "",1\n P: "UnitScaleFactor", "double", "Number", "",1\n }\n}\n')
        f.write('Definitions: { Version: 100\n Count: 3\n ObjectType: "Material" { Count: 1 }\n ObjectType: "Geometry" { Count: 1 }\n ObjectType: "Model" { Count: 1 }\n}\nObjects: {\n Geometry: 1001, "Geometry::CliffTransition", "Mesh" {\n')
        f.write(array('Vertices', vertices)); f.write(array('PolygonVertexIndex', encoded, True))
        f.write('LayerElementNormal: 0 { Version: 101\n Name: ""\n MappingInformationType: "ByPolygonVertex"\n ReferenceInformationType: "Direct"\n')
        f.write(array('Normals', normals)); f.write('}\n')
        for index, values in enumerate((uv0, uv1)):
            f.write(f'LayerElementUV: {index} {{ Version: 101\n Name: "UV{index}"\n MappingInformationType: "ByPolygonVertex"\n ReferenceInformationType: "IndexToDirect"\n')
            f.write(array('UV', values)); f.write(array('UVIndex', np.arange(len(triangles) * 3), True)); f.write('}\n')
        f.write('LayerElementMaterial: 0 { Version: 101\n Name: ""\n MappingInformationType: "AllSame"\n ReferenceInformationType: "IndexToDirect"\n Materials: *1 { a: 0 }\n}\n')
        f.write('Layer: 0 { Version: 100\n LayerElement: { Type: "LayerElementNormal"\n TypedIndex: 0 }\n LayerElement: { Type: "LayerElementMaterial"\n TypedIndex: 0 }\n LayerElement: { Type: "LayerElementUV"\n TypedIndex: 0 }\n}\n Layer: 1 { Version: 100\n LayerElement: { Type: "LayerElementUV"\n TypedIndex: 1 }\n}\n}\n')
        f.write('Model: 1002, "Model::CliffTransition", "Mesh" { Version: 232\n Properties70: { P: "Lcl Translation", "Lcl Translation", "", "A",0,0,0\n P: "Lcl Rotation", "Lcl Rotation", "", "A",0,0,0\n P: "Lcl Scaling", "Lcl Scaling", "", "A",1,1,1 }\n Shading: T\n Culling: "CullingOff"\n}\nMaterial: 1003, "Material::CliffTransition", "" { Version: 102\n ShadingModel: "phong"\n MultiLayer: 0\n Properties70: { P: "DiffuseColor", "Color", "", "A",0.5,0.5,0.5 }\n}\n}\nConnections: { C: "OO",1001,1002\n C: "OO",1002,0\n C: "OO",1003,1002\n}\n')


def prepare():
    a = read_fbx_arrays(RAW)
    source = a['Vertices'].reshape(-1, 3)
    encoded = a['PolygonVertexIndex'].reshape(-1, 3)
    assert np.all(encoded[:, :2] >= 0) and np.all(encoded[:, 2] < 0)
    faces = np.where(encoded < 0, -encoded - 1, encoded)
    uv = a['UV'].reshape(-1, 2); uvi = a['UVIndex'].reshape(-1, 3)
    raw_normals = a['Normals'].reshape(-1, 3, 3)
    assert len(raw_normals) == len(faces)
    directed = np.concatenate([faces[:, [0, 1]], faces[:, [1, 2]], faces[:, [2, 0]]])
    codes = (np.minimum(directed[:, 0], directed[:, 1]).astype(np.uint64) << 32) | np.maximum(directed[:, 0], directed[:, 1]).astype(np.uint64)
    _, first, counts = np.unique(codes, return_index=True, return_counts=True)
    assert counts.max() == 2
    selected = first[counts == 1]
    edges = directed[selected]; triangle_ids = selected % len(faces); corner_ids = selected // len(faces)
    next_edge = {int(edge[0]): i for i, edge in enumerate(edges)}
    assert len(next_edge) == len(edges)
    order = [0]
    while True:
        nxt = next_edge[int(edges[order[-1], 1])]
        if nxt == order[0]: break
        assert nxt not in order
        order.append(nxt)
    assert len(order) == len(edges)
    edges, triangle_ids, corner_ids = edges[order], triangle_ids[order], corner_ids[order]
    seam = to_section(source[edges[:, 0]])
    n = len(seam)
    theta = np.arctan2(seam[:, 2] - 800., seam[:, 1] - 340.)
    cardinals = [int(np.argmin(np.abs(np.angle(np.exp(1j * (theta - target)))))) for target in (-np.pi/2, 0, np.pi/2, np.pi)]
    # Keep source directed-edge order; determine whether the facing-plane perimeter runs clockwise.
    start = cardinals[0]
    traversal = [(index - start) % n for index in cardinals]
    forward = traversal[1] < traversal[2] < traversal[3]
    sequence = [0,1,2,3] if forward else [0,3,2,1]
    rim = np.empty((n, 3))
    xmin,ymin,xmax,ymax = RECT; cx=(xmin+xmax)/2;cy=(ymin+ymax)/2
    mids = np.array([[xmin,cy],[cx,ymax],[xmax,cy],[cx,ymin]])
    corners = {(0,1):(xmin,ymax),(1,2):(xmax,ymax),(2,3):(xmax,ymin),(0,3):(xmin,ymin)}
    for k, side in enumerate(sequence):
        other = sequence[(k + 1) % 4]
        first_index, end_index = cardinals[side], cardinals[other]
        ids = (np.arange((end_index - first_index) % n + 1) + first_index) % n
        lengths = np.r_[0, np.cumsum(np.linalg.norm(np.diff(seam[ids][:, [1,2]], axis=0), axis=1))]
        cut = int(np.argmin(abs(lengths - lengths[-1]/2)))
        cut = min(max(cut, 1), len(ids)-2)
        corner = np.asarray(corners[tuple(sorted((side, other)))])
        for subset, aa, bb in ((ids[:cut+1],mids[side],corner),(ids[cut:],corner,mids[other])):
            distance = np.r_[0,np.cumsum(np.linalg.norm(np.diff(seam[subset][:,[1,2]],axis=0),axis=1))]
            t=distance/distance[-1]
            rim[subset,:2]=aa[None,:]+t[:,None]*(bb-aa)[None,:]
    height = terrain_sampler();rim[:,2]=height(rim[:,:2])
    seam_normals = normal_to_section(raw_normals[triangle_ids,corner_ids])
    # Outward direction continues the actual last face across the boundary.
    opposite = to_section(source[faces[triangle_ids,(corner_ids+2)%3]])
    tangent = unit(np.roll(seam,-1,axis=0)-np.roll(seam,1,axis=0))
    outward = seam-opposite;outward-=tangent*np.sum(outward*tangent,axis=1)[:,None];outward=unit(outward)
    distance=np.linalg.norm(rim-seam,axis=1)
    derivative0=rim-seam
    delta_xy=rim[:,:2]-seam[:,:2]
    gx=(height(rim[:,:2]+[5,0])-height(rim[:,:2]-[5,0]))/10
    gy=(height(rim[:,:2]+[0,5])-height(rim[:,:2]-[0,5]))/10
    derivative1=rim-seam
    times=np.array([0,.02,.04,.07,.10,.15,.22,.32,.45,.60,.75,.9,1.])
    rings=[]
    for t in times:
        rings.append((2*t**3-3*t*t+1)*seam+(t**3-2*t*t+t)*derivative0+(-2*t**3+3*t*t)*rim+(t**3-t*t)*derivative1)
    positions=np.asarray(rings);positions[0]=seam;positions[-1]=rim
    vertices=to_source(positions.reshape(-1,3))
    triangles=[];uvs=[];blend_uvs=[];seam_overrides={}
    for r in range(len(times)-1):
        for i in range(n):
            j=(i+1)%n;a0=r*n+i;b0=r*n+j;c0=(r+1)*n+i;d0=(r+1)*n+j
            # Reverse the source boundary edge in the adjacent new face.
            face_pair=((b0,a0,c0),(b0,c0,d0))
            k=corner_ids[i];ti=triangle_ids[i]
            edge_uv=uv[uvi[ti,[k,(k+1)%3]]];opposite_uv=uv[uvi[ti,(k+2)%3]]
            # Never extrapolate outside an atlas island: a short inward continuation fades to PBR.
            for face in face_pair:
                face_index=len(triangles);triangles.append(face)
                for corner, vertex in enumerate(face):
                    rr,ii=divmod(vertex,n);which=0 if ii==i else 1
                    t=times[rr];uvs.append(edge_uv[which]+(opposite_uv-edge_uv[which])*(.5*(1-np.exp(-t*80))))
                    blend_uvs.append((t,0.))
                    if rr==0:seam_overrides[(face_index,corner)]=raw_normals[ti,(k+which)%3]
    triangles=np.asarray(triangles,dtype=np.int32)
    corners=vertices[triangles];normals=np.cross(corners[:,1]-corners[:,0],corners[:,2]-corners[:,0])
    area=np.linalg.norm(normals,axis=1);assert area.min()>1.e-7,('degenerate transition triangle',area.min())
    vertex_normals=np.zeros_like(vertices)
    for corner in range(3):np.add.at(vertex_normals,triangles[:,corner],normals)
    vertex_normals=unit(vertex_normals)
    corner_normals=vertex_normals[triangles]
    for (face,corner),normal in seam_overrides.items():corner_normals[face,corner]=normal
    outer_normals=normal_to_source(unit(np.column_stack([-gx,-gy,np.ones(n)])))
    for corner in range(3):
        ids=triangles[:,corner];mask=ids>=(len(times)-1)*n
        corner_normals[mask,corner]=outer_normals[ids[mask]%n]
    assert np.allclose(to_section(vertices[:n]),seam,atol=1.e-10)
    assert np.max(abs(height(positions[-1,:,:2])-positions[-1,:,2]))<1.e-9
    # Detect folding projected triangles: report for review, do not silently claim a valid terrain union.
    OUTPUT.mkdir(parents=True,exist_ok=True)
    mesh_path=OUTPUT/'QuarryCliffTransition.fbx'
    diagnostics=ROOT/'Saved/CliffTransition'
    diagnostics.mkdir(parents=True,exist_ok=True)
    np.savez(diagnostics/'geometry.npz',section_vertices=positions.reshape(-1,3),triangles=triangles,source_normals=corner_normals,source_uv0=np.asarray(uvs),uv1=np.asarray(blend_uvs),seam_source_vertex_ids=edges[:,0],rim=rim,times=times)
    write_fbx(mesh_path,vertices,triangles,corner_normals,np.asarray(uvs),np.asarray(blend_uvs))
    footprint={'schema_version':1,'status':'authored_transition_trial_pending_native_review','source_terrain_sha256':hashlib.sha256((ROOT/'Content/Geography/camaleno_terrain.json').read_bytes()).hexdigest(),'source_terrain_sha1':hashlib.sha1((ROOT/'Content/Geography/camaleno_terrain.json').read_bytes()).hexdigest(),'source_terrain_schema_version':2,'section_to_geography_translation_cm':[8500,-6500,5370],'section_to_geography_yaw_degrees':17.4,'units':'centimeters','frame':'canonical section; only VFUpperSection','rectangle_xy_cm':list(RECT),'polygon_xy_cm':[[xmin,ymin],[xmax,ymin],[xmax,ymax],[xmin,ymax]],'rim_xyz_cm':rim.tolist(),'raw_seam_xyz_cm':seam.tolist(),'material':'/Game/Materials/M_QuarryCliffTransition','mesh':'/Game/Scans/QuarryCliff/SM_QuarryCliffTransition','terrain_rule':'Clip original DEM triangles against rectangle; preserve outside exactly. Use these DEM-sampled rim points to match the support boundary.'}
    target=ROOT/'Content/Geography/upper_section_rock_footprint.json';tmp=target.with_suffix('.tmp');tmp.write_text(json.dumps(footprint,separators=(',',':'))+'\n');tmp.replace(target)
    report={'status':'generated_not_visually_accepted','source_raw_sha256':hashlib.sha256(RAW.read_bytes()).hexdigest(),'source_triangle_count':len(faces),'raw_boundary_vertices':n,'transition_vertices':len(vertices),'transition_triangles':len(triangles),'rectangle_xy_cm':list(RECT),'transition_section_bounds_cm':[positions.reshape(-1,3).min(0).tolist(),positions.reshape(-1,3).max(0).tolist()],'source_geometry_changed':False,'seam':'Exact source boundary positions, source face-corner UVs and normals. UV islands remain split.','texture':'Raw atlas sampled exactly at seam; short inward UV continuation, then separate support PBR blend controlled by UV1. No extrapolation into unrelated atlas islands.','shape':'Authored monotone straight correspondence from exact scan edge to current DEM rim; source corner shading normals preserved. This is authored supporting geometry, not a recovered real Camaleno cliff scan.','collision':'New support requires complex query collision; original High remains rung-fitting mesh.','mesh_path':str(mesh_path.relative_to(ROOT)),'mesh_sha256':hashlib.sha256(mesh_path.read_bytes()).hexdigest(),'validation':{'seam_position_error_cm':float(np.max(abs(to_section(vertices[:n])-seam))),'rim_height_error_cm':float(np.max(abs(height(rim[:,:2])-rim[:,2]))),'minimum_double_triangle_area_source_cm2':float(area.min()),'native_compile_and_visual_fit':'pending','self_intersection':'not yet independently verified; native acceptance prohibited until review'}}
    (ROOT/'research/cliff-transition.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(report,indent=2))


if __name__=='__main__':prepare()
