"""Reference-inspired cargo container. Run inside Blender: -- out seed detail L W H variant"""
import bpy,sys,pathlib,random,math,json
sys.path.insert(0,str(pathlib.Path(__file__).resolve().parent))
from pbr86 import maps
from mathutils import Vector
args=sys.argv[sys.argv.index('--')+1:]; out=pathlib.Path(args[0]); seed=int(args[1]); high=int(args[2]); L,W,H=map(float,args[3:6]); variant=args[6]; rng=random.Random(seed)
out.mkdir(parents=True,exist_ok=True)
bpy.ops.object.select_all(action='SELECT'); bpy.ops.object.delete(use_global=False)
for c in list(bpy.data.collections): bpy.data.collections.remove(c)
for m in list(bpy.data.materials): bpy.data.materials.remove(m)
scene=bpy.context.scene; groups={}; parts=[]
for n in ['01 Hull','02 Frame','03 Side ribs','04 Doors','05 Hardware','06 Roof','07 Markings']:
 c=bpy.data.collections.new(n); scene.collection.children.link(c); groups[n[:2]]=c

def material(name,col,metal,rough,wear=False):
 m=bpy.data.materials.new(name); m.diffuse_color=(*col,1); m.use_nodes=True
 nt=m.node_tree; p=nt.nodes.get('Principled BSDF'); p.inputs['Base Color'].default_value=(*col,1); p.inputs['Metallic'].default_value=metal; p.inputs['Roughness'].default_value=rough
 if wear:
  index=len(bpy.data.materials); paths=maps(out/'textures','surface_%02d'%index,col,rough,seed+index)
  for i,path in enumerate(paths):
   im=bpy.data.images.load(str(path),check_existing=False); im.colorspace_settings.name='sRGB' if i==0 else 'Non-Color'; im.pack()
   node=nt.nodes.new('ShaderNodeTexImage'); node.image=im; node.label=path.stem; node.location=(-650,250-i*270)
   if i==0: nt.links.new(node.outputs['Color'],p.inputs['Base Color'])
   elif i==1: nt.links.new(node.outputs['Color'],p.inputs['Roughness'])
   else:
    nm=nt.nodes.new('ShaderNodeNormalMap'); nm.inputs['Strength'].default_value=.45; nm.location=(-300,-300); nt.links.new(node.outputs['Color'],nm.inputs['Color']); nt.links.new(nm.outputs['Normal'],p.inputs['Normal'])
 return m
paint=material('01 | worn blue-grey enamel',rng.choice([(.43,.50,.55),(.46,.52,.56),(.41,.48,.53)]),.55,.42,True)
plate=material('02 | door enamel',(.48,.51,.53),.58,.38,True); dark=material('03 | graphite structure',(.055,.072,.085),.72,.36,True); black=material('04 | recess and rubber',(.018,.025,.03),.15,.68); metal=material('05 | machined steel',(.38,.43,.46),.85,.26); red=material('06 | faded red stripe',(.32,.055,.065),.35,.55,True)
def finish(o,name,m,g,b):
 o.name=name; o.data.materials.append(m)
 for c in list(o.users_collection): c.objects.unlink(o)
 groups[g].objects.link(o)
 if b:
  mod=o.modifiers.new('Edge chamfer','BEVEL'); mod.width=b; mod.segments=2; mod=o.modifiers.new('Weighted normals','WEIGHTED_NORMAL')
 parts.append(o); return o

def box(name,loc,dim,m,g,b=.02):
 bpy.ops.mesh.primitive_cube_add(size=1,location=loc); o=bpy.context.object; o.scale=dim; bpy.ops.object.transform_apply(location=False,rotation=False,scale=True); return finish(o,name,m,g,min(b,min(dim)*.35))
def rod(name,loc,r,d,m,g='05',axis='Z'):
 bpy.ops.mesh.primitive_cylinder_add(vertices=16,radius=r,depth=d,location=loc); o=bpy.context.object
 if axis=='X': o.rotation_euler[1]=math.pi/2
 if axis=='Y': o.rotation_euler[0]=math.pi/2
 return finish(o,name,m,g,.008)
# Hull and continuous frame
box('Sealed cargo body',(0,0,H/2),(L-.22,W-.22,H-.20),dark,'01',.09)
for z in (.13,H-.13):
 for s in (-1,1):
  box('Long perimeter rail',(0,s*(W/2-.07),z),(L,.18,.24),paint,'02',.045)
  box('End perimeter rail',(s*(L/2-.06),0,z),(.20,W,.24),dark,'02',.04)
for x in (-L/2+.12,L/2-.12):
 for y in (-W/2+.12,W/2-.12):
  box('Corner column',(x,y,H/2),(.26,.26,H-.15),paint,'02',.055)
  for z in (.16,H-.16): box('Reinforced corner cap',(x,y,z),(.36,.36,.32),metal,'02',.055)
# Side walls: recessed dark bed and evenly spaced vertical raised fins.
for s in (-1,1):
 y=s*(W/2-.045)
 box('Side recessed field',(0,y,H/2),(L-.48,.10,H-.48),black,'03',.035)
 n=max(8,round((L-.65)/.23)); pitch=(L-.65)/n
 for i in range(n):
  x=-L/2+.325+(i+.5)*pitch
  box('Vertical pressed rib',(x,y+s*.065,H/2),(pitch*.58,.12,H-.65),paint,'03',.025)
 for x in (-L/2+.29,L/2-.29):
  box('Side jamb',(x,y+s*.06,H/2),(.16,.16,H-.35),paint,'02',.03)
 # narrow identification stripe confined to front jamb
 box('Faded side stripe',(L/2-.30,y+s*.15,H*.55),(.025,.012,H*.65),red,'07',.003)
def face_plate(name, x, yc, zc, width, height, depth, chamfer, mat, group):
 # Extruded octagonal outline in the YZ plane; true clipped corners.
 a=width/2; b=height/2; c=min(chamfer,a*.4,b*.4)
 outline=[(-a+c,-b),(a-c,-b),(a,-b+c),(a,b-c),(a-c,b),(-a+c,b),(-a,b-c),(-a,-b+c)]
 verts=[(xx,yc+y,zc+z) for xx in (x-depth/2,x+depth/2) for y,z in outline]
 n=len(outline); faces=[tuple(reversed(range(n))),tuple(range(n,2*n))]
 faces += [(i,(i+1)%n,(i+1)%n+n,i+n) for i in range(n)]
 mesh=bpy.data.meshes.new(name); mesh.from_pydata(verts,[],faces); mesh.update()
 o=bpy.data.objects.new(name,mesh); scene.collection.objects.link(o)
 return finish(o,name,mat,group,min(.012,depth*.2))
# Front at +X: paired door leaves, center recess and two rods.
x=L/2+.025
box('Front gasket',(x,0,H/2),(.12,W-.35,H-.36),black,'04',.03)
for s in (-1,1):
 y=s*W*.245
 box('Door leaf',(x+.08,y,H/2),(.12,W*.47,H-.48),plate,'04',.035)
 # raised outer face with central channel and stepped horizontal embossing
 # Three clipped armour plates leave two actual recessed channels exposing the leaf.
 # The backing leaf is darker in these gaps via inset channel liners.
 for lo,hi,label in ((.105,.515,'Lower armour'),(.545,.585,'Bridge armour'),(.615,.895,'Upper armour')):
  face_plate(label,x+.155,s*W*.29,H*(lo+hi)/2,W*.34,H*(hi-lo),.08,.045,plate,'04')
 for z in (H*.53,H*.60):
  box('Channel recessed liner',(x+.146,s*W*.29,z),(.012,W*.265,H*.027),dark,'04',.003)
  box('Channel lower lip',(x+.185,s*W*.29,z-H*.016),(.025,W*.26,.012),metal,'04',.003)
 # angled upper vents represented by dark inset slats
 for i in range(5):
  o=box('Upper diagonal vent',(x+.205,s*(W*.32+i*.035),H*.84),(.014,.018,H*.075),black,'04',.003); o.rotation_euler[0]=s*.35
 # lower grille
 box('Lower vent recess',(x+.207,s*W*.35,H*.18),(.018,W*.09,H*.13),dark,'04',.008)
 if high:
  for j in range(6): box('Vent louvre',(x+.22,s*W*.35,H*.125+j*H*.019),(.02,W*.075,.012),metal,'05',.003)
 ry=s*W*.055
 rod('Central locking rod',(x+.23,ry,H/2),.026,H-.38,metal)
 for z in (.22,H*.70,H*.81,H-.22):
  box('Rod guide',(x+.22,ry,z),(.10,.12,.07),dark,'05',.012)
 box('Lock handle',(x+.27,ry,H*.34),(.10,.13,.26),dark,'05',.02)
 box('Handle inset',(x+.326,ry,H*.34),(.015,.055,.14),black,'05',.004)
 for z in (H*.20,H*.79):
  hy=s*(W/2-.18); box('Hinge block',(x+.15,hy,z),(.19,.19,.23),dark,'05',.025); rod('Hinge pin',(x+.16,hy,z),.035,.31,metal)
  if high: rod('Hinge bolt',(x+.255,hy,z),.028,.025,metal,axis='X')
 box('Faded door edge stripe',(x+.15,s*(W/2-.22),H/2),(.015,.022,H-.62),red,'07',.003)
# roof recessed plate and longitudinal frame
box('Roof bed',(0,0,H-.065),(L-.25,W-.25,.12),dark,'06',.025)
for i in range(3):
 x=-L/2+.25+(L-.5)*(i+.5)/3
 box('Roof inset panel',(x,0,H+.005),((L-.5)/3-.07,W-.48,.07),plate,'06',.025)
for s in (-1,1): box('Roof edge rail',(0,s*(W/2-.14),H+.01),(L-.12,.15,.10),paint,'06',.02)
# Rear closure
box('Rear closure',(-L/2,0,H/2),(.10,W-.4,H-.4),plate,'01',.04)
# Reference-inspired secondary hardware: mechanical details, not random scatter.
if high:
 for side in (-1,1):
  # End frame fasteners and locking rod collars
  for z in (H*.12,H*.32,H*.68,H*.88):
   rod('Jamb recessed washer',(L/2+.18,side*(W/2-.20),z),.040,.018,black,'05','X')
   rod('Jamb hex-style bolt',(L/2+.194,side*(W/2-.20),z),.024,.018,metal,'05','X')
  for z in (.20,H-.20):
   rod('Lock rod collar',(L/2+.255,side*W*.055,z),.039,.07,metal,'05')
  # Narrow service grille near door edge
  yy=side*(W/2-.31)
  box('Service grille bed',(L/2+.19,yy,H*.38),(.025,.085,H*.20),black,'04',.006)
  for j in range(8):
   box('Service grille slat',(L/2+.21,yy,H*.29+j*H*.024),(.025,.068,.012),metal,'05',.003)
  # Side wall end-frame screws
  for x0 in (-L/2+.28,L/2-.28):
   for z in (H*.16,H*.84):
    rod('Side jamb fastener',(x0,side*(W/2+.10),z),.028,.025,metal,'05','Y')
# Report evaluated mesh bounds and counts; modifiers are included.
bpy.context.view_layer.update()
deps=bpy.context.evaluated_depsgraph_get()
verts=faces=0; bounds=[]; missing=[]
for o in parts:
 ev=o.evaluated_get(deps); mesh=ev.to_mesh()
 verts+=len(mesh.vertices); faces+=len(mesh.polygons)
 if not o.data.materials: missing.append(o.name)
 bounds.extend([ev.matrix_world @ Vector(c) for c in ev.bound_box])
 ev.to_mesh_clear()
actual=[round(max(v[i] for v in bounds)-min(v[i] for v in bounds),4) for i in range(3)]
# Save portable geometry and export; procedural noise is Blender-only (not baked for GLB).
bpy.ops.object.select_all(action='DESELECT')
for o in parts: o.select_set(True)
bpy.context.view_layer.objects.active=parts[0]
bpy.ops.wm.save_as_mainfile(filepath=str(out/'asset.blend'))
bpy.ops.export_scene.gltf(filepath=str(out/'asset.glb'),export_format='GLB',use_selection=True,export_apply=True)
(out/'report.json').write_text(json.dumps({'version':'8.9','design':'Reference-inspired container with clipped armour plates and recessed channels','seed':seed,'nominal_dimensions_m':[L,W,H],'objects':len(parts),'evaluated_vertices':verts,'evaluated_faces':faces,'actual_bounds_m':actual,'missing_materials':missing,'detail':'High' if high else 'Draft','note':'UV texture maps are packed in BLEND and exported to GLB; UVs use primitive defaults, not a unified atlas. Hardware extends beyond nominal dimensions. Variant field reserved; this design is fixed.'},indent=2),encoding='utf-8')

from lod87 import build_lods
build_lods(out, parts, L, W, H)
