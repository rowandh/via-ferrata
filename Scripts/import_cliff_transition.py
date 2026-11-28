"""Import the bounded derived cliff transition; run only in serialized Unreal prepare.

Source scan and accepted material assets stay unchanged. Generated geometry is rebuilt
only when its recorded file digest changes; the experimental material keeps tuning.
"""
from pathlib import Path
import hashlib
import json
import math
import runpy
import unreal

ROOT=Path(unreal.Paths.project_dir()).resolve()
LIB=unreal.EditorAssetLibrary
EDIT=unreal.MaterialEditingLibrary
H=runpy.run_path(str(Path(__file__).with_name('create_materials.py')),run_name='transition_helpers')
node,connect,output,scalar,finish=(H[k] for k in ('node','connect','output','scalar','finish'))
MATERIAL='/Game/Materials/M_QuarryCliffTransition'
MESH='/Game/Scans/QuarryCliff/SM_QuarryCliffTransition'


def add_outer_geography(mat):
    """Match import_geography.py at UV1.X=1 without changing the inner graph."""
    geography=unreal.load_asset('/Game/Materials/M_CamalenoGeographyDetail')
    if not isinstance(geography,unreal.Material):raise RuntimeError('Accepted geography material missing')
    textures=[unreal.load_asset('/Game/Textures/T_CamalenoPNOA_'+name) for name in ('Region','Local','Near')]
    ground=[unreal.load_asset('/Game/Textures/T_ForestGround_'+name) for name in ('Normal','Roughness')]
    if any(texture is None for texture in textures+ground):raise RuntimeError('Geography rim textures missing')
    metres=EDIT.get_material_default_scalar_parameter_value(geography,'GroundDetailMetres')
    if not math.isfinite(metres) or metres<=0:raise RuntimeError('Invalid accepted geography GroundDetailMetres')
    properties=(unreal.MaterialProperty.MP_BASE_COLOR,unreal.MaterialProperty.MP_NORMAL,
                unreal.MaterialProperty.MP_ROUGHNESS,unreal.MaterialProperty.MP_SPECULAR)
    original=[(EDIT.get_material_property_input_node(mat,p),EDIT.get_material_property_input_node_output_name(mat,p)) for p in properties]
    if any(source is None for source,_ in original[:3]):raise RuntimeError('Inner transition PBR inputs missing')
    if original[3][0] is None:original[3]=(scalar(mat,0.5,-2900,12400),'')  # Unreal's unconnected specular default.

    def custom(label,code,inputs,kind,x,y):
        fields=[]
        for name,_,_ in inputs:
            field=unreal.CustomInput();field.set_editor_property('input_name',name);fields.append(field)
        expression=node(mat,unreal.MaterialExpressionCustom,x,y,description=label,code=code,inputs=fields,output_type=kind)
        for name,source,pin in inputs:connect(source,expression,name,pin)
        return expression
    f1,f2,f3=(unreal.CustomMaterialOutputType.CMOT_FLOAT1,unreal.CustomMaterialOutputType.CMOT_FLOAT2,unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    photo_uv=[node(mat,unreal.MaterialExpressionTextureCoordinate,-3500,8000+i*700,coordinate_index=i+2) for i in range(3)]
    base=node(mat,unreal.MaterialExpressionTextureSample,-3200,8000,texture=textures[0])
    connect(photo_uv[0],base,'');base_pin='RGB'
    for index in (1,2):
        y=8000+index*700
        clamped=node(mat,unreal.MaterialExpressionSaturate,-3250,y)
        connect(photo_uv[index],clamped,'')
        detail=node(mat,unreal.MaterialExpressionTextureSample,-3000,y,texture=textures[index])
        connect(clamped,detail,'')
        # Exact geography feather: the nearest UV border over the same 0.02 width.
        alpha=custom('Geography image edge feather',
                     'return saturate(min(min(U.x,1.0-U.x),min(U.y,1.0-U.y))*50.0);',
                     [('U',photo_uv[index],'')],f1,-2750,y+250)
        blend=node(mat,unreal.MaterialExpressionLinearInterpolate,-2500,y)
        connect(base,blend,'A',base_pin);connect(detail,blend,'B','RGB');connect(alpha,blend,'Alpha')
        base,base_pin=blend,''

    # Match add_ground_detail exactly: near-image green mask, 100-200m fade,
    # world-XY repeat, half-strength normalized normal, and 0.9 base roughness.
    photo=node(mat,unreal.MaterialExpressionTextureSample,-3200,10200,texture=textures[2])
    connect(photo_uv[2],photo,'')
    world=node(mat,unreal.MaterialExpressionWorldPosition,-3500,10600)
    camera=node(mat,unreal.MaterialExpressionCameraPositionWS,-3500,10800)
    mask=custom('Geography ground-detail mask',
                'return saturate((Photo.g/(max(Photo.r,Photo.b)+0.005)-1.12)*3.0)*saturate((20000.0-distance(P,C))/10000.0);',
                [('Photo',photo,'RGB'),('P',world,''),('C',camera,'')],f1,-2850,10400)
    scale=node(mat,unreal.MaterialExpressionScalarParameter,-3500,11200,parameter_name='GroundDetailMetres',default_value=metres)
    ground_uv=custom('Geography ground scan UV','return P.xy/(Metres*100.0);',[('P',world,''),('Metres',scale,'')],f2,-3200,11200)
    normal=node(mat,unreal.MaterialExpressionTextureSample,-2900,11200,texture=ground[0],sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
    roughness=node(mat,unreal.MaterialExpressionTextureSample,-2900,11500,texture=ground[1],sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
    connect(ground_uv,normal,'');connect(ground_uv,roughness,'')
    detail_normal=custom('Geography half-strength ground normal','return normalize(lerp(float3(0,0,1),N,Mask*0.5));',
                         [('N',normal,'RGB'),('Mask',mask,'')],f3,-2600,11200)
    detail_roughness=custom('Geography ground roughness','return lerp(0.9,R,Mask);',
                            [('R',roughness,'R'),('Mask',mask,'')],f1,-2600,11500)
    geometry_normal=node(mat,unreal.MaterialExpressionVertexNormalWS,-3500,11800)
    # UV0 follows the Raw scan atlas, so its tangent basis cannot orient the
    # geography normal. Reconstruct the regional-UV basis, matching terrain's
    # UV-derived tangent direction/handedness, then convert to this mesh's basis.
    world_normal=custom('Geography regional-UV normal basis','''
float3 n=normalize(N),px=ddx(P),py=ddy(P);
float2 ux=ddx(U*10000.0),uy=ddy(U*10000.0);
float determinant=ux.x*uy.y-uy.x*ux.y;
if(abs(determinant)<1.e-12) return n;
float3 tx=(px*uy.y-py*ux.y)/determinant;
float3 ty=(py*ux.x-px*uy.x)/determinant;
tx=normalize(tx-n*dot(n,tx));
float3 by=normalize(cross(n,tx));
if(dot(by,ty)<0.0) by=-by;
return normalize(tx*Detail.x+by*Detail.y+n*Detail.z);
''',[('P',world,''),('U',photo_uv[0],''),('N',geometry_normal,''),('Detail',detail_normal,'')],f3,-2300,11200)
    tangent_normal=node(mat,unreal.MaterialExpressionTransform,-2050,11200,
                        transform_source_type=unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_WORLD,
                        transform_type=unreal.MaterialVectorCoordTransform.TRANSFORM_TANGENT)
    connect(world_normal,tangent_normal,'')
    seam=node(mat,unreal.MaterialExpressionTextureCoordinate,-2600,12100,coordinate_index=1)
    outer=custom('Support to exact geography rim','return smoothstep(0.70,1.0,T.x);',[('T',seam,'')],f1,-2300,12100)
    replacements=((base,base_pin),(tangent_normal,''),(detail_roughness,''),(scalar(mat,0.1,-2050,12400),''))
    for i,(replacement,pin) in enumerate(replacements):
        mix=node(mat,unreal.MaterialExpressionLinearInterpolate,-1700,10100+i*650)
        connect(original[i][0],mix,'A',original[i][1]);connect(replacement,mix,'B',pin);connect(outer,mix,'Alpha');output(mix,properties[i])
    LIB.set_metadata_tag(mat,'VF.CliffTransitionVersion','2')
    LIB.set_metadata_tag(mat,'VF.GeographyRimUVs','regional=2;local=3;near=4;outer=smoothstep(0.70,1,UV1.x)')
    finish(mat)
    unreal.log('Transition v2: unchanged Raw/PBR inner seam; PNOA color and geography normal/roughness/specular at outer rim. Native shading validation required.')
    return mat


def make_material():
    mat=unreal.load_asset(MATERIAL) if LIB.does_asset_exist(MATERIAL) else None
    if mat:
        version=LIB.get_metadata_tag(mat,'VF.CliffTransitionVersion')
        if version=='2':return mat
        if version!='1':
            raise RuntimeError('Incomplete transition material; inspect isolated trial before repair')
        return add_outer_geography(mat)
    mat=LIB.duplicate_asset('/Game/Materials/M_QuarryCliffRaw',MATERIAL)
    if not isinstance(mat,unreal.Material):raise RuntimeError('Could not clone Raw material for transition')
    props=(unreal.MaterialProperty.MP_BASE_COLOR,unreal.MaterialProperty.MP_NORMAL,unreal.MaterialProperty.MP_ROUGHNESS)
    original=[(EDIT.get_material_property_input_node(mat,p),EDIT.get_material_property_input_node_output_name(mat,p)) for p in props]
    if any(n is None for n,_ in original):raise RuntimeError('Raw material has missing PBR input')
    def custom(label,code,inputs,kind,x,y):
        fields=[]
        for name,_,_ in inputs:
            item=unreal.CustomInput();item.set_editor_property('input_name',name);fields.append(item)
        obj=node(mat,unreal.MaterialExpressionCustom,x,y,description=label,code=code,inputs=fields,output_type=kind)
        for name,source,pin in inputs:connect(source,obj,name,pin)
        return obj
    f3=unreal.CustomMaterialOutputType.CMOT_FLOAT3;f1=unreal.CustomMaterialOutputType.CMOT_FLOAT1
    world=node(mat,unreal.MaterialExpressionWorldPosition,-2700,5000)
    normal=node(mat,unreal.MaterialExpressionVertexNormalWS,-2700,5200)
    period=node(mat,unreal.MaterialExpressionScalarParameter,-2700,5400,parameter_name='TransitionRockMetres',default_value=2.)
    uv=custom('Transition physical scale','return P / max(Metres*100.0,1.0);',[('P',world,''),('Metres',period,'')],f3,-2450,5000)
    weights=custom('Transition projection weights','float3 w=pow(abs(normalize(N)),4.0);return w/max(dot(w,float3(1,1,1)),0.0001);',[('N',normal,'')],f3,-2450,5300)
    textures=[unreal.load_asset('/Game/Textures/T_Limestone_'+s) for s in ('BaseColor','Normal','Roughness')]
    if any(t is None for t in textures):raise RuntimeError('Existing limestone scan maps missing')
    samples=[]
    for axis,mask in enumerate(((False,True,True),(True,False,True),(True,True,False))):
        projection=node(mat,unreal.MaterialExpressionComponentMask,-2200,5600+axis*900,r=mask[0],g=mask[1],b=mask[2],a=False)
        connect(uv,projection,'');row=[]
        for k,texture in enumerate(textures):
            sample=node(mat,unreal.MaterialExpressionTextureSample,-1950,5600+axis*900+k*250,texture=texture,sampler_type=(unreal.MaterialSamplerType.SAMPLERTYPE_COLOR,unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL,unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)[k])
            connect(projection,sample,'');row.append(sample)
        samples.append(row)
    results=[]
    for kind in (0,2):
        results.append(custom('Transition PBR blend','return X*W.x+Y*W.y+Z*W.z;',[(name,samples[i][kind],'RGB' if kind==0 else 'R') for i,name in enumerate(('X','Y','Z'))]+[('W',weights,'')],f3 if kind==0 else f1,-1650,5600+kind*450))
    wn=custom('Transition world normal','''float3 n=normalize(N);
float3 nx=float3(n.x*X.z,n.y+X.x,n.z+X.y);
float3 ny=float3(n.x+Y.x,n.y*Y.z,n.z+Y.y);
float3 nz=float3(n.x+Z.x,n.y+Z.y,n.z*Z.z);
return normalize(nx*W.x+ny*W.y+nz*W.z);''',[(name,samples[i][1],'RGB') for i,name in enumerate(('X','Y','Z'))]+[('N',normal,''),('W',weights,'')],f3,-1650,6050)
    tn=node(mat,unreal.MaterialExpressionTransform,-1400,6050,transform_source_type=unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_WORLD,transform_type=unreal.MaterialVectorCoordTransform.TRANSFORM_TANGENT)
    connect(wn,tn,'')
    seam=node(mat,unreal.MaterialExpressionTextureCoordinate,-1650,7200,coordinate_index=1)
    blend=custom('Exact scan seam to support','return smoothstep(0.0,0.12,T.x);',[('T',seam,'')],f1,-1400,7200)
    for i,replacement in enumerate((results[0],tn,results[1])):
        mix=node(mat,unreal.MaterialExpressionLinearInterpolate,-1100,5600+i*450)
        connect(original[i][0],mix,'A',original[i][1]);connect(replacement,mix,'B');connect(blend,mix,'Alpha');output(mix,props[i])
    EDIT.set_base_material_usage(mat,unreal.MaterialUsage.MATUSAGE_NANITE,True)
    LIB.set_metadata_tag(mat,'VF.CliffTransitionVersion','1');finish(mat)
    return add_outer_geography(mat)


def import_transition():
    source=ROOT/'Assets/Generated/CliffTransition/QuarryCliffTransition.fbx'
    footprint=ROOT/'Content/Geography/upper_section_rock_footprint.json'
    if not source.is_file() or not footprint.is_file():
        unreal.log('No generated cliff transition yet; leaving opt-in geometry absent.');return
    data=json.loads(footprint.read_text())
    actual=hashlib.sha256((ROOT/'Content/Geography/camaleno_terrain.json').read_bytes()).hexdigest()
    if data.get('schema_version')!=1 or data.get('source_terrain_sha256')!=actual:
        raise RuntimeError('Cliff transition was generated against different terrain; regenerate first')
    material=make_material();digest=hashlib.sha256(source.read_bytes()).hexdigest()
    mesh=unreal.load_asset(MESH) if LIB.does_asset_exist(MESH) else None
    if not mesh or LIB.get_metadata_tag(mesh,'VF.SourceSHA256')!=digest:
        options=unreal.FbxImportUI()
        for k,v in {'import_mesh':True,'import_as_skeletal':False,'import_materials':False,'import_textures':False,'automated_import_should_detect_type':False,'mesh_type_to_import':unreal.FBXImportType.FBXIT_STATIC_MESH}.items():options.set_editor_property(k,v)
        imp=options.get_editor_property('static_mesh_import_data')
        for k,v in {'convert_scene':False,'convert_scene_unit':True,'coordinate_system_policy':unreal.CoordinateSystemPolicy.KEEP_XYZ_AXES,'combine_meshes':True,'auto_generate_collision':False,'build_nanite':True,'generate_lightmap_u_vs':False,'normal_import_method':unreal.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS}.items():imp.set_editor_property(k,v)
        task=unreal.AssetImportTask()
        for k,v in {'filename':str(source),'destination_path':'/Game/Scans/QuarryCliff','destination_name':'SM_QuarryCliffTransition','automated':True,'save':True,'replace_existing':True,'factory':unreal.FbxFactory(),'options':options}.items():task.set_editor_property(k,v)
        unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task]);mesh=unreal.load_asset(MESH)
    if not isinstance(mesh,unreal.StaticMesh):raise RuntimeError('Cliff transition mesh import failed')
    bounds=mesh.get_bounds().box_extent
    report=json.loads((ROOT/'research/cliff-transition.json').read_text())
    lo,hi=report['transition_section_bounds_cm']
    expected=[(hi[1]-lo[1])/2.8,(hi[2]-lo[2])/2.8,(hi[0]-lo[0])/2.8]
    if any(abs(a-b)>0.5 for a,b in zip((bounds.x,bounds.y,bounds.z),expected)):
        raise RuntimeError(f'Transition import axis/scale mismatch: {bounds}; expected {expected}')
    mesh.set_material(0,material)
    nanite=mesh.get_editor_property('nanite_settings')
    nanite.set_editor_property('fallback_relative_error',0.0)
    nanite.set_editor_property('fallback_percent_triangles',1.0)
    mesh.set_editor_property('nanite_settings',nanite)
    body=mesh.get_editor_property('body_setup');body.set_editor_property('collision_trace_flag',unreal.CollisionTraceFlag.CTF_USE_COMPLEX_AS_SIMPLE);body.set_editor_property('double_sided_geometry',True)
    LIB.set_metadata_tag(mesh,'VF.SourceSHA256',digest);LIB.set_metadata_tag(mesh,'VF.SourceTerrainSHA256',actual)
    LIB.save_loaded_asset(mesh)
    unreal.log('Cliff transition imported; exact Raw seam, authored DEM rim, complex query collision. Native visual validation required.')


if __name__=='__main__':import_transition()
