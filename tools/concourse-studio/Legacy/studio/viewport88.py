"""Dependency-free GLB inspection viewport. Static triangle meshes, flat shading."""
import json, struct, math, pathlib, tkinter as tk
from tkinter import ttk, filedialog, messagebox
HERE=pathlib.Path(__file__).resolve().parent

def mul(a,b):
 return [[sum(a[i][k]*b[k][j] for k in range(4)) for j in range(4)] for i in range(4)]
I=[[1,0,0,0],[0,1,0,0],[0,0,1,0],[0,0,0,1]]
def matrix(n):
 if 'matrix' in n:
  a=n['matrix']; return [[a[j*4+i] for j in range(4)] for i in range(4)]
 x,y,z,w=n.get('rotation',[0,0,0,1]); s=n.get('scale',[1,1,1]); t=n.get('translation',[0,0,0])
 r=[[1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w)], [2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w)], [2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y)]]
 return [[r[i][j]*s[j] for j in range(3)]+[t[i]] for i in range(3)]+[[0,0,0,1]]
def load_glb(path):
 data=path.read_bytes(); magic,ver,total=struct.unpack_from('<4sII',data); assert magic==b'glTF' and ver==2 and total==len(data),'Not a valid GLB 2 file'
 off=12; doc=None; binary=None
 while off+8<=len(data):
  size,typ=struct.unpack_from('<II',data,off); off+=8; chunk=data[off:off+size]; off+=size
  if typ==0x4e4f534a: doc=json.loads(chunk.decode('utf8').rstrip('\0 '))
  elif typ==0x004e4942: binary=chunk
 if doc is None or binary is None: raise ValueError('Embedded GLB geometry required')
 def accessor(idx):
  a=doc['accessors'][idx]; v=doc['bufferViews'][a['bufferView']]
  if 'sparse' in a or v.get('buffer',0)!=0: raise ValueError('Sparse/external buffers unsupported')
  fmt={5120:'b',5121:'B',5122:'h',5123:'H',5125:'I',5126:'f'}[a['componentType']]; count={'SCALAR':1,'VEC2':2,'VEC3':3,'VEC4':4}[a['type']]; st=struct.Struct('<'+fmt*count); stride=v.get('byteStride',st.size); start=v.get('byteOffset',0)+a.get('byteOffset',0)
  return [st.unpack_from(binary,start+i*stride) for i in range(a['count'])]
 meshes=[]; triangles=[]; points=[]; names=[]
 def visit(idx,parent):
  n=doc['nodes'][idx]; m=mul(parent,matrix(n))
  if 'mesh' in n:
   name=n.get('name','Mesh'); names.append(name)
   for p in doc['meshes'][n['mesh']]['primitives']:
    if p.get('mode',4)!=4 or 'POSITION' not in p['attributes']: continue
    if 'extensions' in p and 'KHR_draco_mesh_compression' in p['extensions']: raise ValueError('Compressed meshes unsupported')
    raw=accessor(p['attributes']['POSITION']); verts=[tuple(sum(m[i][j]*v[j] for j in range(3))+m[i][3] for i in range(3)) for v in raw]; points.extend(verts)
    ids=[v[0] for v in accessor(p['indices'])] if 'indices' in p else list(range(len(verts)))
    mat=doc.get('materials',[]); color=[.65,.68,.72,1]
    if 'material' in p: color=mat[p['material']].get('pbrMetallicRoughness',{}).get('baseColorFactor',color)
    rgb=tuple(max(0,min(255,int(255*(max(0,c)**(1/2.2))))) for c in color[:3])
    for i in range(0,len(ids)-2,3): triangles.append((verts[ids[i]],verts[ids[i+1]],verts[ids[i+2]],rgb,name))
  for child in n.get('children',[]): visit(child,m)
 for root in doc['scenes'][doc.get('scene',0)]['nodes']: visit(root,I)
 if not points or not triangles: raise ValueError('No supported triangle meshes')
 return triangles,points,names

class Viewer(tk.Toplevel):
 def __init__(self,master=None):
  super().__init__(master); self.title('Concourse | V8.8 Mesh Inspector'); self.geometry('1100x720'); self.minsize(760,480); self.configure(bg='#20262e'); self.tris=[]; self.names=[]; self.center=(0,0,0); self.radius=1; self.yaw=.65; self.pitch=.35; self.zoom=1.; self.pan=[0.,0.]; self.mode=tk.StringVar(value='Solid'); self.status=tk.StringVar(value='Open a GLB or select a generated asset.'); self.pending=None; self.drag=None
  bar=ttk.Frame(self,padding=6); bar.pack(fill='x'); ttk.Button(bar,text='Open GLB',command=self.open).pack(side='left'); ttk.Button(bar,text='Fit view',command=self.fit).pack(side='left',padx=5); ttk.Button(bar,text='Reference',command=self.reference).pack(side='left'); ttk.Combobox(bar,textvariable=self.mode,values=('Solid','Wireframe'),state='readonly',width=12).pack(side='right'); self.mode.trace_add('write',lambda *a:self.schedule())
  body=ttk.Panedwindow(self,orient='horizontal'); body.pack(fill='both',expand=True); self.canvas=tk.Canvas(body,bg='#151a20',highlightthickness=0); body.add(self.canvas,weight=5); side=ttk.Frame(body,padding=6); body.add(side,weight=1); ttk.Label(side,text='Mesh nodes').pack(anchor='w'); self.list=tk.Listbox(side,width=25,bg='#242c35',fg='#e4e9ee'); self.list.pack(fill='both',expand=True); ttk.Label(self,textvariable=self.status,wraplength=1000).pack(fill='x',padx=8,pady=5)
  self.canvas.bind('<Configure>',lambda e:self.schedule()); self.canvas.bind('<ButtonPress-1>',lambda e:self.start(e,'orbit')); self.canvas.bind('<B1-Motion>',self.move); self.canvas.bind('<ButtonPress-2>',lambda e:self.start(e,'pan')); self.canvas.bind('<B2-Motion>',self.move); self.canvas.bind('<ButtonPress-3>',lambda e:self.start(e,'pan')); self.canvas.bind('<B3-Motion>',self.move); self.canvas.bind('<MouseWheel>',lambda e:self.scale(1.15 if e.delta>0 else 1/1.15)); self.canvas.bind('<Button-4>',lambda e:self.scale(1.15)); self.canvas.bind('<Button-5>',lambda e:self.scale(1/1.15))
 def open(self):
  p=filedialog.askopenfilename(parent=self,filetypes=[('Binary glTF','*.glb')]);
  if p: self.load(pathlib.Path(p))
 def load(self,p):
  try:
   tris,pts,names=load_glb(p); lo=[min(v[i] for v in pts) for i in range(3)]; hi=[max(v[i] for v in pts) for i in range(3)]; self.center=tuple((lo[i]+hi[i])/2 for i in range(3)); self.radius=max(1e-6,math.sqrt(sum((hi[i]-lo[i])**2 for i in range(3)))/2)
   self.tris=tris; self.names=names; self.list.delete(0,'end'); [self.list.insert('end',n) for n in names]; self.status.set(f'{p.name} | {len(tris):,} triangles | {len(names)} mesh nodes | Left drag orbit • right/middle drag pan • wheel zoom | Flat colour preview'); self.fit()
  except Exception as e: messagebox.showerror('Cannot open GLB',str(e),parent=self)
 def fit(self): self.zoom=1.; self.pan=[0.,0.]; self.yaw=.65; self.pitch=.35; self.schedule()
 def start(self,e,mode): self.drag=(e.x,e.y,mode)
 def move(self,e):
  if not self.drag:return
  x,y,m=self.drag; dx=e.x-x; dy=e.y-y; self.drag=(e.x,e.y,m)
  if m=='orbit': self.yaw+=dx*.009; self.pitch=max(-1.5,min(1.5,self.pitch+dy*.009))
  else: self.pan[0]+=dx; self.pan[1]+=dy
  self.schedule()
 def scale(self,k): self.zoom=max(.1,min(8,self.zoom*k)); self.schedule()
 def schedule(self):
  if self.pending is None: self.pending=self.after(40,self.draw)
 def draw(self):
  self.pending=None; c=self.canvas; c.delete('all'); w=c.winfo_width(); h=c.winfo_height();
  if not self.tris: c.create_text(w/2,h/2,text='Open a generated GLB to inspect the mesh',fill='#aebbc8'); return
  cy,sy=math.cos(self.yaw),math.sin(self.yaw); cp,sp=math.cos(self.pitch),math.sin(self.pitch); k=min(w,h)*.40*self.zoom/self.radius
  def project(v):
   x,y,z=[v[i]-self.center[i] for i in range(3)]; a=cy*x+sy*z; b=-sy*x+cy*z; return (w/2+self.pan[0]+a*k,h/2+self.pan[1]-(cp*y-sp*b)*k,sp*y+cp*b)
  polys=[]
  for a,b,d,col,name in self.tris:
   p,q,r=project(a),project(b),project(d); ux=q[0]-p[0]; uy=q[1]-p[1]; vx=r[0]-p[0]; vy=r[1]-p[1]; area=ux*vy-uy*vx
   if abs(area)<.05:continue
   u=[b[i]-a[i] for i in range(3)]; v=[d[i]-a[i] for i in range(3)]; normal=[u[1]*v[2]-u[2]*v[1],u[2]*v[0]-u[0]*v[2],u[0]*v[1]-u[1]*v[0]]; norm=math.sqrt(sum(t*t for t in normal)) or 1; shade=.45+.5*abs(sum(normal[i]*(-.35,.8,.48)[i] for i in range(3))/norm); rgb='#%02x%02x%02x'%tuple(int(v*shade) for v in col); polys.append(((p[2]+q[2]+r[2])/3,(p[0],p[1],q[0],q[1],r[0],r[1]),rgb))
  for _,coords,col in sorted(polys,key=lambda x:x[0]):
   if self.mode.get()=='Wireframe': c.create_polygon(*coords,fill='',outline='#8295a8',width=1)
   else: c.create_polygon(*coords,fill=col,outline=col,width=1)
 def reference(self):
  p=HERE/'reference_container.jpeg'; win=tk.Toplevel(self); win.title('Reference container');
  try:
   from PIL import Image,ImageTk
   im=Image.open(p); im.thumbnail((650,650)); photo=ImageTk.PhotoImage(im); label=ttk.Label(win,image=photo); label.image=photo; label.pack()
  except ImportError:
   import os
   win.destroy()
   if os.name=='nt': os.startfile(str(p))
   else: messagebox.showinfo('Reference',str(p),parent=self)
if __name__=='__main__':
 root=tk.Tk(); root.withdraw(); v=Viewer(root); v.protocol('WM_DELETE_WINDOW',root.destroy); root.mainloop()
