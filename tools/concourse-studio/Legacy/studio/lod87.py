"""Run after reference86.py in the same Blender process. Source blend stays intact."""
import bpy, json, pathlib, math
from mathutils import Vector

def build_lods(out, parts, L, W, H):
 out=pathlib.Path(out); records=[]
 original_scene=bpy.context.window.scene
 # Work on independent mesh copies; preserve source scene and its packed materials.
 def export_level(level):
  copies=[]; removed=[]
  bpy.ops.object.select_all(action='DESELECT')
  for src in parts:
   name=src.name.lower()
   # Only small secondary hardware is omitted at distance; keep major locking rods.
   tiny=any(t in name for t in ('bolt','fastener','washer','collar','rod guide','hinge pin','vent louvre','grille slat','handle inset','diagonal vent','stripe'))
   if level==2 and tiny:
    removed.append(src.name); continue
   obj=src.copy(); obj.data=src.data.copy(); original_scene.collection.objects.link(obj)
   obj.name='LOD%d_%s'%(level,src.name)
   # Keep bevels on major surfaces at LOD1; reduce segment count. At LOD2 remove bevels.
   for mod in list(obj.modifiers):
    if mod.type=='BEVEL':
     if level==2: obj.modifiers.remove(mod)
     else: mod.segments=1
    elif mod.type=='WEIGHTED_NORMAL' and level==2: obj.modifiers.remove(mod)
   obj.select_set(True); copies.append(obj)
  if not copies: raise RuntimeError('No LOD objects')
  bpy.context.view_layer.objects.active=copies[0]; bpy.context.view_layer.update()
  deps=bpy.context.evaluated_depsgraph_get(); verts=faces=0
  for o in copies:
   e=o.evaluated_get(deps); m=e.to_mesh(); verts+=len(m.vertices); faces+=len(m.polygons); e.to_mesh_clear()
  path=out/('asset_LOD%d.glb'%level)
  bpy.ops.export_scene.gltf(filepath=str(path),export_format='GLB',use_selection=True,export_apply=True)
  records.append({'level':level,'file':path.name,'objects':len(copies),'evaluated_vertices':verts,'evaluated_faces':faces,'omitted':removed})
  for o in copies:
   mesh=o.data; bpy.data.objects.remove(o,do_unlink=True)
   if mesh.users==0: bpy.data.meshes.remove(mesh)
 for level in (1,2): export_level(level)
 # Separate simple collision proxy, not included in visual exports.
 bpy.ops.object.select_all(action='DESELECT')
 bpy.ops.mesh.primitive_cube_add(size=1,location=(0,0,H/2)); obj=bpy.context.object
 obj.name='COLLISION_hull'; obj.scale=(L,W,H); bpy.ops.object.transform_apply(location=False,rotation=False,scale=True)
 bpy.ops.export_scene.gltf(filepath=str(out/'collision_box.glb'),export_format='GLB',use_selection=True)
 bpy.data.objects.remove(obj,do_unlink=True)
 report={'version':'8.7','lods':records,'collision':'Nominal hull box only; excludes protruding hardware. Engine-specific collision setup may be required.','note':'LOD1 reduces bevel segments; LOD2 removes bevels and selected small details. No automatic retopology or visual quality guarantee.'}
 (out/'lod_report.json').write_text(json.dumps(report,indent=2),encoding='utf-8')
