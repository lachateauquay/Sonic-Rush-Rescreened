"""Cut each zone's painted backdrop into layers that scroll at their own speed.

The cartridge holds one flat picture per zone. Its sky, water, scenery and
foreground are separated here by colour and outline, and what was hidden behind
a cut is completed from the same picture. Only palette indices are written, so
fades, water tint and animated signs keep working. The game draws the original
picture instead when this file is missing or does not match the loaded tiles.

usage: parallax_art.py ROM OUTPUT
"""
import struct, sys
import numpy as np
from PIL import Image
from cartridge import Rom, maybe_decompress

rom=Rom.load(sys.argv[1]); FILES={f.path:rom.data[f.start:f.end] for f in rom.files}
def image(z):
    a=FILES[f'/bg/z{z}1.bbg']; t,p,m=struct.unpack_from('<3I',a,8); w,h=struct.unpack_from('<2H',a,0x18)
    T=np.frombuffer(maybe_decompress(a[t:]),np.uint8)
    pal=np.frombuffer(a[m+4:m+516],'<u2'); M=np.frombuffer(a[p+4:p+4+w*h*2],'<u2'); T=np.stack([T&15,T>>4],-1).reshape(-1,8,8)
    idx=np.zeros((h*8,w*8),np.uint8)
    for i,e in enumerate(M):
        x,y=i%w,i//w
        k=e&1023; g=T[k] if k<len(T) else np.zeros((8,8),np.uint8)
        if e&1024: g=g[:,::-1]
        if e&2048: g=g[::-1]
        g=np.where(g,g+16*(e>>12),0)
        idx[y*8:y*8+8,x*8:x*8+8]=g
    rgb=np.stack([(pal&31)*255//31,((pal>>5)&31)*255//31,((pal>>10)&31)*255//31],-1).astype(np.uint8)
    return idx,rgb
SOLID=255
FADE=0x8000      # the first sixteen rows blend into the layer behind
# ---- helpers. A layer is (index image, top row, speed at its first row, speed at its last row)
class Z:
    def __init__(s,z):
        s.i,s.pal=image(z); s.i=s.i.copy(); s.i[s.i==0]=SOLID
        c=s.pal[np.where(s.i==SOLID,0,s.i)].astype(int); s.r,s.g,s.b=c[...,0],c[...,1],c[...,2]
        s.h,s.w=s.i.shape; s.Y,s.X=np.mgrid[0:s.h,0:s.w]
def reflect(x,a,b):
    n=b-a; t=(x-a)%(2*n); return a+np.where(t<n,t,2*n-1-t)
def fill(img,known,y0,y1,a,b,mirror=True):
    """Complete rows y0..y1 from columns a..b of the same rows."""
    w=img.shape[1]; x=np.arange(w); src=reflect(x,a,b) if mirror else a+(x-a)%(b-a)
    sub=img[y0:y1]; k=known[y0:y1]; s=sub[:,src]; ks=k[:,src]
    m=~k&ks; sub[m]=s[m]; k[m]=True
def nearest(img,known,y0=0,y1=None,step=8):
    """Last resort: repeat the closest known texel of the row, keeping the dither phase."""
    w=img.shape[1]
    for y in range(y0,y1 or img.shape[0]):
        k=known[y]
        if k.all() or not k.any(): continue
        for x in np.nonzero(~k)[0]:
            for d in range(step,2*w,step):
                if k[(x-d)%w]: img[y,x]=img[y,(x-d)%w]; break
                if k[(x+d)%w]: img[y,x]=img[y,(x+d)%w]; break
        known[y]=True
def label(m):
    from scipy.ndimage import label as L
    return L(m,np.ones((3,3)))
def drop_small(m,n):
    l,c=label(m); s=np.bincount(l.ravel()); return m&(s[l]>=n)
def grow(m,n=1):
    from scipy.ndimage import binary_dilation as D
    return D(m,np.ones((3,3)),n)
def cut(z,mask,rows=(0,None),x=None):
    o=np.where(mask,z.i,0).astype(np.uint8)[rows[0]:rows[1]]
    return o if x is None else o[:,np.arange(x[0],x[1])%z.w]
def leaf(z):
    skyc=(z.b>=230)&(z.g>=115)&(z.b-z.r>25)|((z.b>=240)&(z.r>=190)&(z.g>=230))
    sky=skyc&(z.Y<168); trunk=(z.X<32)|(z.X>464)
    sky&=~trunk|drop_small(sky,40)
    clear=drop_small(sky,400)
    # the sky
    s=z.i.copy(); k=clear.copy()
    s=s[:168,90:402]; k=k[:168,90:402].copy(); nearest(s,k)
    L=[]
    for a,b,v in ((0,45,1/40),(45,80,1/22),(80,113,1/26),(113,136,1/31),(136,163,1/36),(163,168,1/40)): L.append((s[a:b],a,v,v))
    teal=(z.Y>=168)&(z.Y<326)&(z.b>=130)&(z.g>=139)&(z.r<170)&(z.X>70)&(z.X<385)
    # the canopy. Its crowns sit in rows of sixteen, so each row can move alone.
    c=z.i[168:328,92:332].copy()
    for y in range(80,160): c[y]=c[y-32]      # foreground plants stand in front of the lower rows
    bands=[168,184]+list(range(200,328,16))+[328]
    for n,(a,b) in enumerate(zip(bands,bands[1:])): v=1/34+(1/15-1/34)*n/(len(bands)-2); L.append((c[a-168:b-168],a,v,v))
    # green hills and the valley
    from PIL import ImageDraw
    from scipy.ndimage import binary_fill_holes
    def poly(*p):
        m=Image.new('1',(z.w,z.h)); ImageDraw.Draw(m).polygon(p,fill=1); return np.array(m)
    region=poly((345,225),(356,200),(370,175),(400,150),(400,290),(437,310),(437,322),(397,335),(390,354),(340,360),(312,370),(302,388),(306,405),(290,427),(270,440),(240,448),(215,457),(199,467),(197,400),(192,365),(192,350),(185,335),(165,318),(163,300),(290,290),(355,285),(364,265),(354,235))
    col=lambda *cs: np.any([(z.r==a)&(z.g==b)&(z.b==c) for a,b,c in cs],0)
    front=col((0,57,0),(0,57,8),(0,49,16),(0,49,8),(0,41,16),(16,49,106),(16,57,123),(0,82,164),(90,49,0),(156,82,24),(98,74,24))
    m=region&~front&~((z.b>=145)&(z.Y<312))
    m=binary_fill_holes(drop_small(m,300))&region
    hill=cut(z,m,x=(168,400)); crown=hill[:,-18:]
    hill=np.concatenate([hill]+[crown[:,::-1],crown]*2+[hill[:,::-1]],1)
    low=z.i[:,200:296]; low=low[:,reflect(np.arange(hill.shape[1]),0,96)]
    k=hill>0
    for y in range(312,340): nearest(hill[y:y+1],k[y:y+1],step=1)
    hill[340:446]=low[340:446]; hill[446:]=low[444]
    L.append((hill[150:],150,1/10,1/10))
    behind=poly((345,225),(356,200),(370,175),(396,153),(414,160),(414,250),(437,310),(437,322),(397,335),(390,354),(345,300))&~front&(z.g>z.b+20)&(z.g>z.r+50)&(z.g>=100)
    behind&=(z.X<402)|(z.Y>240)|drop_small(behind,1500)
    near=~sky&~behind&~(teal&(z.X<385))&~m&~((z.Y>=168)&(z.Y<318)&(z.X>70)&(z.X<380)&(z.b>=145)&(z.g>=139))
    near&=~((z.Y>=168)&(z.Y<188)&(z.X>85)&(z.X<390)&(z.b>200))
    near=drop_small(near,60); L.append((cut(z,near),0,1/6,1/6))
    D=dict(sky=sky,teal=teal,mid=m,near=near)
    return L,D
def strip(L,img,y,v): L.append((img.astype(np.uint8),y,v,v))
def mir(img): return np.concatenate([img,img[:,::-1]],1)
def water(z):
    L=[]
    # sky. Behind the town, continue the clouds from the open right side.
    s=z.i[:168].copy(); rng=np.random.RandomState(1)
    from PIL import ImageDraw
    town=Image.new('1',(256,512)); ImageDraw.Draw(town).polygon([(0,82),(48,82),(50,88),(72,88),(72,97),(96,97),(96,105),(120,105),(120,125),(145,125),(145,137),(160,137),(160,160),(176,160),(176,186),(192,186),(192,203),(256,203),(256,224),(0,224)],fill=1); town=np.array(town)
    hole=town[:168]
    src=s.copy(); edge=np.interp(np.arange(256),[0,48,96,145,178,184],[78,78,90,116,156,400])
    bayer=np.array([[0,8,2,10],[12,4,14,6],[3,11,1,9],[15,7,13,5]])
    for y in range(168):
        for x in range(184):
            if (y-edge[x]+9)*16/9>bayer[y&3,x&3]: s[y,x]=src[y,reflect(x,180,254)]
    strip(L,mir(s),0,1/36)
    sea=z.i[168:203,194:255]; strip(L,mir(sea),168,1/24)
    hill=(z.g>z.r+30)&(z.g>=z.b-5)&(z.b<150)&(z.Y>=166)&(z.Y<224)&(z.X<114); 
    hill=drop_small(grow(hill)&(z.g>z.r+20)&((z.b<185)|(z.Y>200))&(z.X<116)&(z.Y>=166)&(z.Y<224),100)
    from scipy.ndimage import binary_fill_holes
    hill=binary_fill_holes(hill)
    t=z.i.copy()
    for y in range(160,224):
        for x in np.nonzero(hill[y])[0]: t[y,x]=t[y-0,reflect(x,120,170)]
    white=np.bincount(t[206:222,130:].ravel()).argmax(); t[204:224]=np.where((z.g>z.r+25)[204:224],white,t[204:224])
    t=np.where(town,t,0)[82:224]; strip(L,mir(t),82,1/13)
    strip(L,mir(np.where(hill,z.i,0)[166:224]),166,1/10)
    # arcade: the wall behind, then its columns and the ledge
    strip(L,z.i[248:512,120:184],248,1/9)
    col=z.i[248:512,56:184].copy(); col[:,64:]=0; strip(L,col,248,1/6)
    strip(L,z.i[224:248,0:240],224,1/6)
    return L
def mirage(z):
    L=[]; from PIL import ImageDraw
    from scipy.ndimage import binary_fill_holes
    strip(L,z.i[:118,224:248],0,1/40)
    sand=z.i[113:194].copy()
    far=(z.Y<150)&(z.X>=250)&(z.X<446); nearb=(z.Y<163)&((z.X<242)|(z.X>=446))
    bg=z.i.copy(); cols=np.arange(224,248)
    bg[:113]=bg[:113][:,224+(np.arange(512)-224)%24]
    for y in range(113,134): bg[y,:250]=bg[y,224+np.arange(250)%24]
    for y in range(134,163): bg[y,:250]=bg[y,reflect(np.arange(250),392,464)]
    for y in range(113,134): bg[y,250:]=bg[y,224+(np.arange(262)+2)%24]
    for y in range(134,150): bg[y,300:392]=bg[y,reflect(np.arange(300,392),392,464)]
    for y in range(134,163): bg[y,464:]=bg[y,reflect(np.arange(464,512),392,464)]
    clear=bg
    diff=lambda m: m&(z.i!=clear)
    sandy=((z.r>220)&(z.g>190)&(z.b>100)|(z.b>200)&(z.b>z.r+15))
    f=binary_fill_holes(drop_small(diff(far)&~sandy,12)); n=diff(nearb)&~sandy; n=binary_fill_holes(drop_small(n,12))
    # the painted shade around the statues belongs to them
    shade=(z.r>225)&(z.g>150)&(z.g<225)&(z.b<110)&(z.Y>=135)&(z.Y<163)&(z.X<245); n|=drop_small(shade,6)
    strip(L,bg[113:134],113,1/24); strip(L,bg[134:194],134,1/13)
    strip(L,np.where(f,z.i,0)[40:150],40,1/18); strip(L,np.where(n,z.i,0)[70:163],70,1/13)
    # temple: wall, facade, and the block course on top
    strip(L,z.i[232:512,np.arange(392,632)%512],232,1/11)
    fac=np.zeros((512,512),bool); fac[232:257,120:392]=1
    for x in (144,208,272,336): fac[257:361,x:x+32]=1
    fac[360:392,120:392]=1; fac[392:512,128:384]=1
    strip(L,np.where(fac,z.i,0)[232:512],232,1/8)
    strip(L,z.i[193:232],193,1/6)
    return L
def night(z):
    L=[]; from scipy.ndimage import binary_fill_holes
    flat=np.bincount(z.i[:100].ravel()).argmax()
    sp=(z.b>z.r+60)&(z.b>=z.g); # sky and stars
    from PIL import ImageDraw
    def poly(*p):
        m=Image.new('1',(512,512)); ImageDraw.Draw(m).polygon(p,fill=1); return np.array(m)
    left=poly((0,512),(0,236),(8,212),(45,190),(54,190),(40,113),(68,113),(66,162),(100,160),(112,158),(97,81),(124,81),(124,150),(132,126),(146,134),(158,124),(170,130),(176,160),(170,192),(184,116),(216,116),(182,205),(190,232),(207,247),(208,362),(216,366),(216,512))
    right=poly((280,512),(280,368),(300,368),(300,340),(296,320),(312,304),(340,302),(345,290),(352,286),(338,207),(364,207),(364,284),(372,262),(408,252),(392,168),(420,168),(420,246),(428,222),(434,224),(436,252),(452,272),(470,292),(480,300),(504,338),(504,452),(512,460),(512,512))
    fl=z.pal[flat].astype(int); skyp=(z.r==fl[0])&(z.g==fl[1])&(z.b==fl[2]); star=(z.r<110)&(z.b>200)&(z.g<215)&(z.r<z.b-90)
    s=np.where(skyp|left|right|((z.X>206)&(z.X<300)&(z.Y>214))|((z.X>270)&(z.X<345)&(z.Y>180)),flat,z.i); s[330:]=flat
    l,c=label(s!=flat)
    for n in range(1,c+1):
        m=l==n; ys,xs=np.nonzero(m)
        if np.ptp(xs)>14 or np.ptp(ys)>14 or (z.r[m]>z.b[m]-60).any(): s[m]=flat
    strip(L,s,0,1/44)
    farm=~left&~right&~skyp&(((z.X>206)&(z.X<300)&(z.Y>219))|((z.X>=300)&(z.X<345)&(z.Y>181)))
    farm=(drop_small(farm,10)|(farm&(z.Y>330)))&(((z.X<300)&(z.Y>219))|drop_small(farm,120)|((z.X>300)&(z.X<344)&(z.Y<222)))&((z.X<300)|(z.X<344))
    f=np.where(farm,z.i,0)
    f[304:512,312:336]=z.i[304-24*3+np.arange(208)%24][:,312:336]; f[304:512,312:319]=0;f[304:512,328:336]=0
    p=z.i[367-24+np.arange(145)%24][:,287:297]; q=f[367:512,287:297]; q[q==0]=p[q==0]
    f[318:,298:304]=0; f[250:,338:346]=0
    strip(L,f[180:,190:490],180,1/15)
    r=right&~(skyp&~binary_fill_holes(right&~skyp)); r&=(z.Y>290)|drop_small(r,60)
    strip(L,np.where(r,z.i,0)[170:],170,1/10)
    strip(L,np.where(left&~(skyp&~binary_fill_holes(left&~skyp)),z.i,0)[84:],84,1/7)
    return L
def crisis(z):
    L=[]
    ship=(z.Y>=92)&(z.Y<170)&((z.X<118)|(z.X>148))
    blue=(z.r<75)&(z.b<232)&(z.Y<143)&((z.Y<124)|(z.b<215))
    wake=(z.i!=z.i[172,130])&(z.Y>=143)&(z.Y<170)
    m=ship&(drop_small(blue&ship,20)|wake)
    strip(L,z.i[:84,120:128],0,1/48)
    c=z.i[84:143,36:186].copy(); k=~grow(m[84:143,36:186],1)
    for y in range(c.shape[0]):
        for x in np.nonzero(~k[y])[0]:
            for d in range(1,40):
                if y-d>=0 and k[y-d,x]: c[y,x]=c[y-d,x]; break
    c[48:]=z.i[132:143,118:148][:,reflect(np.arange(150),0,30)]
    strip(L,mir(c),84,1/30)
    strip(L,np.tile(z.i[143:176,120:128],(1,1)),143,1/22)
    strip(L,np.where(m,z.i,0)[92:170],92,1/17)
    strip(L,z.i[256:410],256,1/10); strip(L,z.i[176:256],176,1/7); strip(L,z.i[410:512],410,1/7)
    return L
def altitude(z):
    # The source leaves eighty empty rows between its two cloud layers.
    L=[]; flat=z.i[10,128]
    strip(L,np.full((256,8),flat),0,0)
    up=z.i[60:240].copy(); up[up==flat]=0; strip(L,up,60,1/24)
    low=z.i[320:512]; L.append((low,224,1/11,FADE))
    return L
def dead(z):
    L=[]
    strip(L,z.i[:184],0,0)
    wall=z.i[240:512].copy()
    floor=np.zeros((272,256),bool); dark=(z.r+z.g+z.b<45)[240:]
    for x in range(256):
        t=next((y for y in range(158,182) if dark[y:y+5,x].all()),176); floor[t:,x]=1
    w=wall.copy(); clean=w[:,100:148]
    for y in range(156,272): w[y]=clean[min(y,172),reflect(np.arange(256),0,48)]
    strip(L,w,240,1/11); strip(L,np.where(floor,wall,0)[150:],390,1/7)
    strip(L,z.i[184:248],184,1/7)
    return L

def dither(a,pal):
    """Mark texels of a two-colour pattern that repeats every two or four
    columns. The game keeps those patterns still on the screen, because a
    checkerboard that moves one texel at a time blinks."""
    c=pal[a].astype(int); out=np.zeros(a.shape,np.uint8)
    at=lambda v,k:np.roll(v,-k,1)
    near=np.ones(a.shape,bool)
    for k in (1,2,3): near&=np.abs(c-at(c,k)).max(-1)<=66
    for period,flag in ((4,3),(2,1)):
        m=near.copy()
        for k in range(period if period==4 else 2): m&=(at(a,k)==at(a,k+period))&(at(a,k)>0)
        m&=(a!=at(a,1))|(a!=at(a,2))|(a!=at(a,3))
        for k in range(2*period): out[np.roll(m,k,1)]=flag
    return out if a.shape[1]%4==0 else np.minimum(out,1)

ZONES=[lambda z:leaf(z)[0],water,mirage,night,crisis,altitude,dead]
with open(sys.argv[2],'wb') as f:
    f.write(b'RPX2')
    for n,make in enumerate(ZONES):
        z=Z(n+1); layers=make(z)
        # A few rows of the source picture identify the tiles in memory.
        rows=(8,100,200,232,330,360,440,500)
        f.write(struct.pack('<H',len(layers)))
        for y in rows: f.write(struct.pack('<H',y)+np.where(z.i[y,:256]==SOLID,0,z.i[y,:256]).astype(np.uint8).tobytes())
        for img,y,v,flag in layers: f.write(struct.pack('<4H',y,*img.shape,round(v*65536)|(FADE if flag==FADE else 0))+img.tobytes()+dither(img,z.pal).tobytes())
