"""Tileable, deterministic UV-space PBR maps. Blender Python / stdlib only."""
import math, random, struct, zlib
from pathlib import Path

def png(path, w, h, rgb):
 def chunk(t,d): return struct.pack('!I',len(d))+t+d+struct.pack('!I',zlib.crc32(t+d)&0xffffffff)
 raw=b''.join(b'\0'+bytes(rgb[y*w*3:(y+1)*w*3]) for y in range(h))
 Path(path).write_bytes(b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('!2I5B',w,h,8,2,0,0,0))+chunk(b'IDAT',zlib.compress(raw,6))+chunk(b'IEND',b''))

def maps(folder, name, col, rough, seed, n=256):
 folder=Path(folder); folder.mkdir(parents=True,exist_ok=True); rng=random.Random(seed)
 # Periodic low-frequency fields and sparse, wrapped scratches.
 waves=[(rng.randint(1,9),rng.randint(1,9),rng.random()*6.283,rng.uniform(.2,1)) for _ in range(12)]
 scratches=[(rng.randrange(n),rng.randrange(n),rng.randrange(3,25),rng.uniform(-.4,.4)) for _ in range(45)]
 marks=[0.]*(n*n)
 for x,y,length,slope in scratches:
  for k in range(length): marks[((y+round(k*slope))%n)*n+(x+k)%n]=rng.uniform(.3,1)
 height=[]; base=bytearray(); roughmap=bytearray()
 def srgb(v):
  v=max(0,min(1,v)); return 12.92*v if v<=.0031308 else 1.055*v**(1/2.4)-.055
 for y in range(n):
  for x in range(n):
   v=sum(a*math.sin(2*math.pi*(kx*x+ky*y)/n+p) for kx,ky,p,a in waves)/8
   grain=rng.uniform(-1,1); scratch=marks[y*n+x]; dirt=max(0,-v-.12)
   factor=1+.12*v+.025*grain-.25*dirt+.18*scratch
   base.extend(round(255*srgb(c*factor)) for c in col)
   r=max(.05,min(.95,rough+.13*dirt+.035*grain-.10*scratch)); roughmap.extend([round(r*255)]*3)
   height.append(.08*v+.018*grain-.12*scratch)
 normal=bytearray()
 for y in range(n):
  for x in range(n):
   dx=(height[y*n+(x+1)%n]-height[y*n+(x-1)%n])*1.5; dy=(height[((y+1)%n)*n+x]-height[((y-1)%n)*n+x])*1.5
   v=(-dx,dy,1); mag=math.sqrt(sum(c*c for c in v)); normal.extend(round((c/mag*.5+.5)*255) for c in v)
 paths=[]
 for suffix,data in [('basecolor',base),('roughness',roughmap),('normal',normal)]:
  path=folder/(name+'_'+suffix+'.png'); png(path,n,n,data); paths.append(path)
 return paths
