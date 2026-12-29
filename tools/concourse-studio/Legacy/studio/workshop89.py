"""Standalone procedural workshop; no web server or AI dependencies."""
import tkinter as tk
from tkinter import ttk, filedialog, messagebox
import pathlib, json, subprocess, threading, os, sys, shutil, time, uuid
HERE=pathlib.Path(__file__).resolve().parent
CFG=HERE/'blender_config.json'
KINDS=('Cargo container',)
class Workshop(tk.Tk):
 def __init__(self):
  super().__init__(); self.title('Concourse | Desktop Workshop 8.9'); self.geometry('850x650'); self.minsize(700,500)
  self.exe=tk.StringVar(); self.kind=tk.StringVar(value=KINDS[0]); self.seed=tk.StringVar(value='1'); self.detail=tk.StringVar(value='High'); self.status=tk.StringVar(value='Ready'); self.busy=False; self.last=None
  self.variant=tk.StringVar(value='Standard'); self.length=tk.StringVar(value='6.0'); self.width=tk.StringVar(value='2.5'); self.height=tk.StringVar(value='3.0')
  try: self.exe.set(json.loads(CFG.read_text(encoding='utf-8')).get('executable',''))
  except (OSError,ValueError): pass
  s=ttk.Style(self); s.theme_use('clam'); s.configure('.',background='#20262e',foreground='#e4e9ee',fieldbackground='#303944'); self.configure(bg='#20262e')
  f=ttk.Frame(self,padding=18); f.pack(fill='both',expand=True)
  ttk.Label(f,text='CONCOURSE  /  PROCEDURAL WORKSHOP',font=('Segoe UI',17,'bold')).pack(anchor='w')
  ttk.Label(f,text='V8.9 • Reference geometry workshop').pack(anchor='w',pady=(0,15))
  ttk.Label(f,text='Blender executable').pack(anchor='w'); r=ttk.Frame(f); r.pack(fill='x'); ttk.Entry(r,textvariable=self.exe).pack(side='left',fill='x',expand=True); ttk.Button(r,text='Browse',command=self.browse).pack(side='left',padx=5)
  ttk.Label(f,text='Asset family').pack(anchor='w',pady=(12,2)); ttk.Combobox(f,textvariable=self.kind,values=KINDS,state='readonly').pack(fill='x')
  r=ttk.Frame(f); r.pack(fill='x',pady=10); ttk.Label(r,text='Seed').pack(side='left'); ttk.Entry(r,textvariable=self.seed,width=12).pack(side='left',padx=8); ttk.Label(r,text='Detail').pack(side='left'); ttk.Combobox(r,textvariable=self.detail,values=('Draft','High'),state='readonly',width=10).pack(side='left',padx=8)
  r=ttk.Frame(f); r.pack(fill='x',pady=4); ttk.Label(r,text='Cargo variant').pack(side='left'); ttk.Combobox(r,textvariable=self.variant,values=('Standard',),state='readonly',width=14).pack(side='left',padx=5)
  for label,var in [('L',self.length),('W',self.width),('H',self.height)]:
   ttk.Label(r,text=label).pack(side='left'); ttk.Entry(r,textvariable=var,width=6).pack(side='left',padx=3)
  ttk.Label(f,text='Dimensions in metres (nominal hull); hardware extends beyond hull.').pack(anchor='w')
  ttk.Label(f,text='Creates a separate .blend and GLB with named parts and materials.\nReference-inspired design; dimensions are adjustable.').pack(anchor='w',pady=8)
  self.go=ttk.Button(f,text='Generate procedural asset',command=self.generate); self.go.pack(fill='x',pady=6)
  self.open=ttk.Button(f,text='Open output folder',command=self.open_folder,state='disabled'); self.open.pack(fill='x',pady=4)
  self.inspect=ttk.Button(f,text='Inspect last build / LODs',command=self.inspect_last,state='disabled'); self.inspect.pack(fill='x',pady=4)
  ttk.Label(f,text='Build log').pack(anchor='w',pady=(10,2)); self.log=tk.Text(f,height=10,bg='#151a20',fg='#e4e9ee',wrap='word'); self.log.pack(fill='both',expand=True)
  ttk.Label(f,textvariable=self.status,wraplength=760).pack(anchor='w',pady=6)
  self.protocol('WM_DELETE_WINDOW',self.close)
 def browse(self):
  p=filedialog.askopenfilename(filetypes=[('Blender executable','blender.exe'),('All files','*.*')]);
  if p: self.exe.set(p)
 def generate(self):
  if self.busy:return
  exe=pathlib.Path(self.exe.get().strip().strip('"'))
  if not exe.is_file() or exe.name.lower() not in ('blender.exe','blender'): messagebox.showerror('Blender','Select your installed Blender executable.'); return
  try: seed=int(self.seed.get()); assert 0<=seed<2**31
  except (ValueError,AssertionError): messagebox.showerror('Seed','Enter an integer from 0 to 2147483647.'); return
  kind=self.kind.get(); detail=1 if self.detail.get()=='High' else 0
  try:
   dims=[float(v.get()) for v in (self.length,self.width,self.height)]
   if not all(1<=v<=30 for v in dims): raise ValueError()
  except ValueError: messagebox.showerror('Dimensions','Enter dimensions between 1 and 30 metres.'); return
  variant=self.variant.get()
  try: CFG.write_text(json.dumps({'executable':str(exe)}),encoding='utf-8')
  except OSError as e: messagebox.showerror('Configuration',str(e)); return
  out=HERE.parent/'procedural_library'/(kind.replace(' ','_')+'_'+uuid.uuid4().hex[:10]); out.mkdir(parents=True)
  self.busy=True; self.go.config(state='disabled'); self.open.config(state='disabled'); self.inspect.config(state='disabled'); self.status.set('Building in Blender…'); self.log.delete('1.0','end'); self.log.insert('end',str(out)+'\n')
  def work():
   try:
    cmd=[str(exe),'--background','--factory-startup','--python-exit-code','1','--python',str(HERE/'reference89.py'),'--',str(out),str(seed),str(detail),*[str(v) for v in dims],variant]
    with (out/'build.log').open('w',encoding='utf-8') as log: r=subprocess.run(cmd,stdout=log,stderr=subprocess.STDOUT,creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0))
    if r.returncode or not all((out/n).is_file() for n in ('asset.blend','asset.glb','report.json','asset_LOD1.glb','asset_LOD2.glb','collision_box.glb','lod_report.json')): raise RuntimeError('Build failed; inspect '+str(out/'build.log'))
    msg='Completed: '+str(out); ok=True
   except Exception as e: msg=str(e); ok=False
   self.after(0,self.finish,out,msg,ok)
  threading.Thread(target=work,daemon=True).start()
 def finish(self,out,msg,ok):
  self.busy=False; self.go.config(state='normal'); self.last=out; self.open.config(state='normal'); self.status.set(msg); self.log.insert('end',msg+'\n')
  if ok:
   self.inspect.config(state='normal')
   self.log.insert('end',(out/'report.json').read_text(encoding='utf-8')+'\n')
   self.log.insert('end',(out/'lod_report.json').read_text(encoding='utf-8')+'\n')
 def inspect_last(self):
  if not self.last:return
  from viewport88 import Viewer
  from tkinter import simpledialog
  level=simpledialog.askstring('Inspect mesh','Enter 0 (master), 1 or 2 (LOD), or C (collision):',initialvalue='2',parent=self)
  files={'0':'asset.glb','1':'asset_LOD1.glb','2':'asset_LOD2.glb','c':'collision_box.glb'}
  if level is None:return
  name=files.get(level.strip().lower())
  if not name: messagebox.showerror('LOD','Choose 0, 1, 2 or C.'); return
  v=Viewer(self); v.load(self.last/name)
 def open_folder(self):
  if self.last and os.name=='nt': os.startfile(str(self.last))
 def close(self):
  if self.busy: messagebox.showinfo('Build running','Wait for the build to finish before closing.'); return
  self.destroy()
if __name__=='__main__': Workshop().mainloop()
