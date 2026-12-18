"""Original Headland Observatory kit. Run with a new empty destination, no importer required."""
from math import sin, cos, pi, sqrt, atan2, radians, exp
from pathlib import Path
import json, random, struct, hashlib, shutil, sys

root=Path(__file__).resolve().parents[2]
dest=Path(sys.argv[1]).resolve()
dest.mkdir(parents=True,exist_ok=False)
assets=dest/'Assets'
def write(path,data):
    f=assets/path
    f.parent.mkdir(exist_ok=True,parents=True)
    if isinstance(data,str): data=data.encode('utf8')
    f.write_bytes(data)
    return hashlib.sha256(data).hexdigest()
def dump(d): return json.dumps(d,ensure_ascii=False,allow_nan=False)
def key(i): return '%016x'%i
def add(a,b): return tuple(x+y for x,y in zip(a,b))
def sub(a,b): return tuple(x-y for x,y in zip(a,b))
def mul(a,k): return tuple(x*k for x in a)
def dot(a,b): return sum(x*y for x,y in zip(a,b))
def unit(v): return mul(v,1/sqrt(dot(v,v)))
def cross(a,b): return (a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0])
X,Y,Z=(1,0,0),(0,1,0),(0,0,1)
def basis(n):
    t=unit(cross(n,Y if abs(n[1])<.9 else Z))
    return t,cross(n,t)
def polar(u,v,a): return add(mul(u,cos(a)),mul(v,sin(a)))
def offset(o,u,x,v,y): return add(o,add(mul(u,x),mul(v,y)))

rng=random.Random(117)
def noise(): return rng.uniform(-1,1)
colors={
    'Oolite':((.58,.47,.34),0,.69),'Shell':((.72,.64,.51),0,.62),'Ash':((.28,.235,.19),0,.78),
    'Umber':((.22,.095,.042),0,.46),'Joinery':((.044,.036,.031),.72,.33),
    'Gunmetal':((.15,.17,.18),.93,.25),'Copper':((.88,.48,.21),1,.32),
    'Brass':((.94,.69,.34),1,.21),'Mirror':((.94,.95,.97),1,.065),
    'Bronze':((.38,.21,.096),.9,.45),'Porcelain':((.82,.82,.8),0,.36),
    'Basalt':((.137,.129,.11),0,.92),'Cypress':((.181,.228,.107),0,.87),
    'Myrtle':((.175,.24,.112),0,.89),'Bark':((.117,.068,.034),0,.9),
    'Pine':((.079,.116,.057),0,.9),'Hills':((.098,.148,.133),0,.95),
    'Coast':((.155,.206,.245),0,.9),'Sea':((.019,.077,.103),0,0.4),
    'Grey':((.18,)*3,0,.86),'White':((.82,)*3,0,.86),'Black':((.024,)*3,0,.86)}
for i,r in enumerate([.045,.16,.3,.45,.64,.82,1]): colors['Rough'+str(i)]=((.92,)*3,1,r)
class Mesh:
    def __init__(self): self.data=bytearray();self.index=[];self.lo=[1e9]*3;self.hi=[-1e9]*3
    def vertex(self,p,n,value=1):
        for k in range(3):
            self.lo[k]=min(self.lo[k],p[k]);self.hi[k]=max(self.hi[k],p[k])
        t,_=basis(n)
        tint=value if isinstance(value,tuple) else (value,)*3
        uv=(p[0]/37,-p[2]/37) if self is parts.get('Sea') else ((p[0]+.51*p[2])*.52,(p[1]-.93*p[2])*.52)
        self.data.extend(struct.pack('<16f',*p,*n,*t,1,*uv,*tint,1))
        return len(self.data)//64-1
    def face(self,points,n=None,v=1,normals=None):
        f=cross(sub(points[1],points[0]),sub(points[2],points[0]))
        if dot(f,f)<1e-16: return
        n=n or unit(f)
        if dot(f,n)<0:
            points=points[::-1]
            if normals: normals=normals[::-1]
        ids=[self.vertex(p,normals[i] if normals else n,v) for i,p in enumerate(points)]
        for i in range(2,len(ids)): self.index.extend((ids[0],ids[i-1],ids[i]))
    def encode(self,mid,sid):
        b=self.data; i=self.index
        bounds=(*self.lo,*self.hi)
        payload=b+struct.pack('<%dI'%len(i),*i)+struct.pack('<QIII6fI',sid,0,len(i),3,*bounds,0)
        return struct.pack('<8sIIQQQQIIIIQ32s6f',b'HZGEOM01',1,128,mid,128,128+len(b),128+len(b)+len(i)*4,len(b)//64,len(i),1,64,128+len(payload),hashlib.sha256(payload).digest(),*bounds)+payload
parts={}
def mesh(m): return parts.setdefault(m,Mesh())
def box(m,center,size,b=.016,v=1,axes=(X,Y,Z)):
    # Inset planes, twelve true chamfers and eight triangular corner facets.
    g=mesh(m)
    h=[d*.5 for d in size]; b=min(b,min(h)*.44)
    def point(sign,k):
        p=center
        for j in range(3): p=add(p,mul(axes[j],sign[j]*(h[j]-(0 if j==k else b))))
        return p
    for k in range(3):
        i=(k+1)%3;j=(k+2)%3
        for side in [-1,1]:
            s=[0,0,0];s[k]=side;pts=[]
            for s[i],s[j] in [(-1,-1),(1,-1),(1,1),(-1,1)]: pts.append(point(s,k))
            g.face(pts,mul(axes[k],side),v)
            if not b: continue
            for s[i] in [-1,1]:
                s[j]=-1;a=point(s,k);c=point(s,i)
                s[j]=1;d=point(s,k);e=point(s,i)
                g.face([a,c,e,d],unit(add(mul(axes[k],s[k]),mul(axes[i],s[i]))),v)
                if k==0:
                    for s[j] in [-1,1]: g.face([point(s,l) for l in range(3)],unit(sub(point(s,0),center)),v)
def rod(m,a,b,r,end=None,N=24,v=1):
    g=mesh(m);end=r if end is None else end
    n=unit(sub(b,a));x,z=basis(n)
    for i in range(N):
        u=polar(x,z,2*pi*i/N);w=polar(x,z,2*pi*(i+1)/N)
        p,q=add(a,mul(u,r)),add(a,mul(w,r));s,t=add(b,mul(u,end)),add(b,mul(w,end))
        slope=(r-end)/sqrt(dot(sub(b,a),sub(b,a)))
        nu,nw=(unit(add(k,mul(n,slope))) for k in [u,w])
        g.face([p,q,t,s],nu,v,[nu,nw,nw,nu])
        g.face([a,p,q],mul(n,-1),v);g.face([b,s,t],n,v)
def ring(m,o,n,r,t,N=96,K=12):
    g=mesh(m);x,z=basis(n)
    grid=[]
    for i in range(N):
        u=polar(x,z,2*pi*i/N)
        c=add(o,mul(u,r));row=[]
        for j in range(K):
            v=polar(u,n,2*pi*j/K)
            row.append(g.vertex(add(c,mul(v,t)),v))
        grid.append(row)
    for i,row in enumerate(grid):
        nxt=grid[(i+1)%N]
        for j in range(K):
            k=(j+1)%K;g.index.extend((row[j],nxt[j],nxt[k],row[j],nxt[k],row[k]))
def globe(m,o,scale,N=48,K=24,wild=0,v=1):
    g=mesh(m);rows=[]
    for j in range(K+1):
        a=pi*(j/K-.5);row=[]
        for i in range(N):
            b=i*2*pi/N
            n=(cos(a)*cos(b),sin(a),cos(a)*sin(b))
            p=add(o,tuple(n[l]*scale[l]*(1+wild*noise()*(j>0 and j<K)) for l in range(3)))
            norm=unit(tuple(n[l]/scale[l] for l in range(3)))
            row.append(g.vertex(p,norm,min(1,v*(1+wild*noise()))))
        rows.append(row)
    for j in range(K):
        for i in range(N):
            k=(i+1)%N;a,b,c,d=rows[j][i],rows[j+1][i],rows[j+1][k],rows[j][k]
            if j<K-1: g.index.extend((a,b,c))
            if j: g.index.extend((a,c,d))

def arch(o,axis,rise,width,height,thick,material='Shell'):
    # Elliptical opening with a recessed soffit and individual voussoirs.
    g=mesh(material)
    span=width*.5
    n=unit(cross(axis,Y))
    for i in range(32):
        f=[]
        for a in [i*pi/32,(i+1)*pi/32]:
            x=cos(a)*span
            p=offset(o,axis,x,Y,height+rise*sin(a))
            q=offset(o,axis,x,Y,height+rise+.34)
            f.append([add(p,mul(n,thick*.5)),add(q,mul(n,thick*.5)),add(q,mul(n,-thick*.5)),add(p,mul(n,-thick*.5))])
        a,b=f;v=.965+.034*noise()
        for j,direction in enumerate([n,Y,mul(n,-1),mul(Y,-1)]):
            k=(j+1)%4
            pts=[a[j],a[k],b[k],b[j]]
            normal=unit(cross(sub(pts[1],pts[0]),sub(pts[2],pts[0])))
            g.face(pts,mul(normal,1 if dot(normal,direction)>0 else -1),v)
        g.face(a,axis,v);g.face(b,mul(axis,-1),v)

def instrument(o):
    def at(y): return add(o,(0,y,0))
    for y,h,r,m in [(0,.13,1.06,'Basalt'),(.13,.08,.93,'Bronze'),(.21,.65,.46,'Ash'),(.86,.055,.51,'Copper'),(.915,.11,.31,'Joinery'),(1.025,.12,.27,'Brass')]:
        rod(m,at(y),at(y+h),r,N=72)
    c=at(2.24)
    ring('Copper',c,unit((.19,.05,1)),1.12,.085)
    ring('Brass',c,unit((.19,.05,1)),.972,.018)
    ring('Gunmetal',c,unit((-.4,1,.28)),1.04,.06)
    ring('Brass',c,unit((1,.39,.14)),1.0,.038)
    axis=unit((-.52,.84,-.155))
    rod('Brass',add(c,mul(axis,-1.25)),add(c,mul(axis,1.25)),.043)
    globe('Mirror',c,(.54,.54,.54),96,48)
    # An etched sighting scale with a wider marker at each hour.
    n=unit((.19,.05,1));u,v=basis(n)
    for i in range(96):
        ray=polar(u,v,pi*i/48)
        p=add(add(c,mul(ray,1.12)),mul(n,.085))
        end=.053 if i%4==0 else .024
        rod('Brass',add(p,mul(ray,-end)),add(p,mul(ray,end)),.008 if i%4==0 else .004,N=4)
    for s in [-1,1]: globe('Copper',add(c,mul(axis,1.25)),(.072,)*3,20,12)
    # Hollow engraved meridian marks and radial brass inlay.
    for i in range(48):
        d=polar(X,Z,i*pi/24)
        a=add(at(.134),mul(d,.95))
        rod('Brass',a,add(a,mul(d,.094 if i%4==0 else .045)),.007,N=6)
    for r in (1.21,1.43): ring('Brass',at(.001),Y,r,.009,96,6)

def tree(o,size):
    # Salt-pruned pine. Trunk bends twice before dividing into horizontal shelves.
    def pos(x,y,z): return add(o,mul((x,y,z),size))
    def timber(a,b,r,t): rod('Bark',a,b,r*size,t*size,8,.84+.15*noise())
    box('Basalt',pos(0,.046,0),mul((1.28,.09,1.28),size),.012)
    box('Ash',pos(0,.295,0),mul((1.46,.445,1.46),size),.025)
    box('Bronze',pos(0,.493,0),mul((1.48,.022,1.48),size),.005)
    box('Basalt',pos(0,.521,0),mul((1.33,.016,1.33),size),.01)
    path=[pos(*p) for p in ((0,.49,0),(.09,.94,.05),(.04,1.32,-.02),(-.23,1.74,.01),(-.21,2.14,.04),(-.48,2.51,0),(-.68,2.88,.11))]
    for j,(a,b) in enumerate(zip(path,path[1:])):
        timber(a,b,.112-.014*j,.101-.014*j)
    # Distinct crown planes and an open, windward side.
    for j,(root,angle,span,rise) in enumerate([(2,2.88,1.1,.37),(2,.91,.89,.46),(3,.19,1.28,.4),
            (3,4.35,.87,.49),(3,2.56,1.06,.61),(4,1.49,.84,.34),(4,3.68,1.03,.51),
            (4,5.72,.91,.69),(5,.23,.49,.71),(5,2.75,.78,.51),(6,1.24,.4,.33)]):
        p=path[root]
        if o[0]>0:
            angle+=1.1; span*=.93
        lateral=polar(X,Z,angle)
        q=add(p,mul(add(mul(lateral,span*.36),(.04,rise*.55,.04)),size))
        twig=add(p,mul(add(mul(lateral,span*.78),(-.07,rise*.92,-.02)),size))
        timber(p,q,.054,.037);timber(q,twig,.04,.022)
        for k in range(4):
            a=angle+(-1.1+.72*k)+noise()*.27
            tip=add(twig,mul(add(mul(polar(X,Z,a),.25+.09*noise()),(-.045,.18+.11*noise(),0)),size))
            timber(twig,tip,.018,.007)
            radius=size*(.195+.073*noise())
            globe('Pine',tip,(radius*1.3,radius*.56,radius),8,4,.27,.78+.14*noise())
            for l in range(5):
                u=polar(X,Z,l*2.4+a)
                c=add(tip,mul(add(mul(u,.88),(-.18,.29+.34*noise(),0)),radius))
                globe('Cypress' if l%3 else 'Pine',c,mul((.66,.49,.56),radius),6,3,.41,.85+.27*noise())
                # Irregular fresh shoots along the silhouette.
                for t in range(5):
                    x=polar(X,Z,t*1.25+a)
                    rootp=add(c,mul(x,.38*radius))
                    stem=unit(add(x,(-.47,.73+.49*noise(),0)))
                    leaf=mul(unit(cross(stem,Z)),.088*radius)
                    peak=add(rootp,mul(stem,(.72+.42*noise())*radius))
                    normal=unit(cross(stem,leaf))
                    pts=[add(rootp,leaf),peak,sub(rootp,leaf)]
                    for sign in (-1,1):
                        mesh('Cypress').face(pts,mul(normal,sign),.74+.23*noise())
    for i in range(38):
        at=pos(.52*noise(),.56+.07*noise(),.52*noise())
        globe('Myrtle' if i%2 else 'Pine',at,mul((.13,.13,.13),size),7,4,.33,.73+.23*noise())

def bluffs():
    # Shared vertices, independent rock strata and overlapping spits of land.
    box('Sea',(0,-4,-2710),(12800,.22,5395),0)
    for layer,(m,z,h,begin,end) in enumerate([
        ('Coast',-4320,367,-1.31,.14),('Coast',-3730,281,.29,1.44),
        ('Hills',-1740,97,-1.48,.067),('Hills',-1420,112,.23,1.74),
        ('Basalt',-288,13.6,-1.81,-.145),('Basalt',-230,15.4,.418,1.7)]):
        g=mesh(m);grid=[]
        nx,ny=145,17
        for j in range(ny+1):
            row=[];v=j/ny
            for i in range(nx+1):
                u=i/nx
                t=u if layer%2==0 else 1-u
                w=(.79+.14*cos(17*u+layer)+.077*cos(38*u+v*2)+.058*cos(67*u+layer)+.036*cos(101*u+3.3*v)+.024*noise())
                y=-5.35+h*w*max(0.,sin(pi*v))**.68*(1-t**2.6)
                x=(begin+(end-begin)*u)*(-z)
                depth=z*(1-.41*v-.06*sin(u*13+layer)-.021*cos(u*26))
                row.append((x,y,depth))
            grid.append(row)
        indices=[]
        for j,row in enumerate(grid):
            ids=[]
            for i,p in enumerate(row):
                dv=sub(grid[min(ny,j+1)][i],grid[max(0,j-1)][i])
                du=sub(row[min(nx,i+1)],row[max(0,i-1)])
                n=unit(cross(dv,du))
                c=.77+.05*noise()+.095*sin(11*i/nx+layer)+.073*cos(p[1]*1.9)
                ids.append(g.vertex(p,n,c))
            indices.append(ids)
        for a,b in zip(indices,indices[1:]):
            for i in range(nx): g.index.extend((a[i],b[i],b[i+1],a[i],b[i+1],a[i+1]))
    for i in range(24):
        u=i/24
        center=(-14-18*u,-3.6-.7*noise(),-57+3*noise())
        globe('Basalt',center,(.82+1.6*u,.49+.55*u,1.25),9,5,.31,.88+.11*noise())

def layout():
    # Colonnade, carved imposts and west loggia.
    box('Ash',(0,-.37,-2),(23,.54,22))
    for iz in range(22):
        for ix in range(14):
            x=(ix-6.5)*1.43+(iz%2)*.715
            box('Oolite',(x,-.07,8.2-iz*.96),(1.425,.14,.955),.008,.91+.077*noise())
    for j in range(5):
        z=1.5-j*3.35
        x=-4.48
        for y,h,w,m in [(0,.17,1.08,'Ash'),(.17,.12,.92,'Shell'),(.29,2.16,.78,'Oolite'),(2.45,.105,.86,'Shell'),(2.555,.075,.82,'Copper')]:
            box(m,(x,y+h*.5,z),(w,h,w),.026)
        box('Oolite',(x,3.46,z),(.8,1.66,.78),.006)
        if j<4: arch((x,0,z-1.675),Z,1.32,2.57,2.63,.8)
    box('Oolite',(-6.8,4.34,-5.19),(5.5,.27,15.05))
    box('Joinery',(-6.8,4.49,-5.19),(5.65,.075,15.24))
    box('Ash',(-8.46,2,-5.23),(.31,4.5,15))
    box('Shell',(-4.085,4.162,-5.19),(.084,.12,15.05),.008)
    box('Bronze',(-4.037,4.091,-5.19),(.032,.025,15.05),.005)
    for i in range(46):
        box('Umber',(-8.19,2.12,1.88-.32*i),(.32,4.25,.145))
    # Sun fins supported on a shallow plinth, bronze ties across their upper edges.
    for i in range(10):
        z=1.6-i*1.26
        box('Shell',(4.64,2.1,z),(.54,4.2,.265),.024)
        box('Bronze',(4.37,2.1,z),(.038,4.15,.19),.008)
        box('Ash',(4.64,.08,z),(.59,.16,.32),.007)
        for j in range(3):
            box('Copper',(4.47+j*.17,2.115,z+.137),(.012,3.89,.008),.002)
    box('Shell',(4.66,4.32,-3.76),(1.44,.31,11.84))
    box('Joinery',(4.66,4.52,-3.76),(1.57,.09,11.9))
    box('Ash',(5.56,.28,-3.7),(.76,.56,12.2))
    # The camera is inside this arch.
    for x in [-4.48,4.48]:
        box('Oolite',(x,1.6,1.95),(.83,3.2,.76))
    arch((0,0,1.95),X,1.62,8.13,2.54,.75)
    box('Shell',(0,4.58,1.95),(9.85,.19,1.1))
    for i in range(16):
        box('Umber',(0,4.15,2.49+i*.42),(9.5,.28,.13))
    # Brass transit line and radial studs set flush in the stone.
    for x in (-2.69,-2.59):
        box('Bronze',(x,.001,.96),(.023,.009,11.1),.003)
    for i in range(12):
        z=5.9-i*.9
        rod('Brass',(-2.64,0,z),(-2.64,.006,z),.041 if i%3==0 else .026,N=12)
    # Raised east platform, stepped seating and inset reveals.
    for i in range(3):
        box('Shell',(-.45,.065+.13*i,-7.82-.15*i),(5.98-.2*i,.13,6.46-.3*i),.016,.95)
    for i in range(3):
        box('Ash',(-3.59,.105+i*.21,-4.88),(.81,.21,3.75-.11*i))
    for i in range(6): box('Umber',(-3.91+i*.126,.66,-4.88),(.113,.075,3.67),.01)
    instrument((-.8,.39,-6.74))
    tree((-3.14,0,-2.19),.76);tree((3.83,0,-10.48),.89)
    for x in [-6.5,6.5]:
        box('Oolite',(x,.36,-11.69),(8.1,.72,.4))
        box('Shell',(x,.765,-11.69),(8.18,.09,.51))
    for k in range(7):
        z=1.4-k*1.73
        box('Brass',(2.91,.005,z),(.021,.012,1.73),.003)
        box('Brass',(2.91,.006,z+.39),(.164,.013,.017),.003)
    for z in [-2.0,-7.4]:
        box('Basalt',(3.97,.146,z),(.53,.29,3.42),.026)
        for i in range(53):
            a=(3.96+.15*noise(),.28,z+1.51*noise())
            for j in range(5):
                u=polar(X,Z,2*pi*j/5)
                rod('Myrtle' if i%3 else 'Cypress',a,add(a,add(mul(u,.147),mul(Y,.24+.14*noise()))),.032,.005,5,.78+.17*noise())
    bluffs()

def court():
    box('Grey',(0,-.11,-2),(25,.22,22),.01)
    for x,m in [(-2.8,'Black'),(-1.7,'Grey'),(-.6,'White')]:
        box(m,(x,.022,.6),(.99,.044,.99),.004)
    rod('White',(1.4,0,.3),(1.4,2,.3),.054,N=32)
    globe('Mirror',(-2.55,.87,-1.89),(.87,)*3,80,40)
    for i in range(7): globe('Rough'+str(i),(-1.34+i*.82,.39,-1.94),(.39,)*3)
    box('White',(-3.92,1.32,-2.15),(.13,2.64,3.3))
    box('White',(-3.35,2.65,-2.15),(1.3,.14,3.3))
    box('White',(0,3,-42),(.42,6,.42))
def entity(n,name,p=(0,0,0),angles=(0,0,0),parent=0,order=None,**extra):
    items=dict(TagComponent=dict(Tag=name),Relationship=dict(Parent=parent,Order=n-1 if order is None else order),
               TransformComponent=dict(Translation=p,Rotation=angles,Scale=[1,1,1]),**extra)
    return '  - Entity: '+str(n)+'\n'+''.join('    '+k+': '+dump(v)+'\n' for k,v in items.items())
def emit(name,calibration=False):
    mats=[];meshes=[];nodes=[]
    source=name+'/Source.generated'
    notice='Original procedural architecture and assets for Hazel, Apache-2.0 (Hazel LICENSE).'
    src=write(source,'Headland v1 · '+name+' · see examples/Headland/generate.py\n'+notice)
    def camera(index,label,p,rot,fov):
        return entity(index,label,p,rot,CameraComponent=dict(Camera=dict(ProjectionType=0,PerspectiveFOV=radians(fov),PerspectiveNear=.055 if calibration else .115,PerspectiveFar=650 if calibration else 6000,OrthographicSize=10,OrthographicNear=-1,OrthographicFar=100),Primary=index==1,FixedAspectRatio=False))
    scene='SceneVersion: 3\nScene: '+name+'\n'
    presentation=dict(Mode='SceneReferred',Exposure=0 if calibration else 1.52,Background=[0,0,0,1],OpaqueSamples=1,
        Shadows=dict(Enabled=True,Resolution=2048,Distance=47,SplitLambda=.68,NormalBias=.3,DepthBias=.08,Blend=.1),
        Daylight=dict(Version=1,Linked=True,Sun=2,Manual=calibration,Run=False,Time=6.42,Rate=4,Latitude=36,Day=81,
                      North=0 if calibration else -84,Haze=1.26,Azimuth=124,Elevation=35,Aerial=not calibration))
    if not calibration:
        presentation.update(AmbientOcclusion=dict(Enabled=True,Quality=2,Radius=.79,Strength=1,Falloff=.615))
    scene+='Presentation: '+dump(presentation)+'\nEntities:\n'
    scene+=camera(1,'Arcade' if not calibration else 'Meter',(-.8,1.51,6.89) if not calibration else (0,4.3,8.1),
                  (-.024,-.045,0) if not calibration else (-.397,0,0),52 if not calibration else 46)
    scene+=entity(2,'Helios',angles=(-.72,.58,0),DirectionalLightComponent=dict(Color=[1,.94,.86],Intensity=3.2,Enabled=True))
    scene+=camera(3,'Meridian' if not calibration else 'Post',(-3.31,2.23,-3.89) if not calibration else (1.4,9,.3),
                  (.081,-.74,0) if not calibration else (-pi/2,0,0),56)
    prefab='PrefabVersion: 3\nPrefabRoot: 3\nSceneVersion: 3\nScene: '+name+'\nPresentation: {"Mode":"DisplayReferred","Background":[0,0,0,1]}\nEntities:\n'+entity(3,name,order=0)
    for i,(m,g) in enumerate(parts.items()):
        ident=10+i*4;meshId=ident+1;slot=ident+2;node=ident+3
        base=name+'/'+m
        mat=base+'.hmat';model=base+'.hmesh';geometry=name+'/generations/'+key(2)+'/'+m+'.hgeom'
        color,metal,roughness=colors[m]
        material=(root/'Hazel/Resources/Templates/Native/Direct_v1/Surface.hmat').read_text().splitlines()
        for j,line in enumerate(material):
            for field,v in [('Name',m),('BaseColor',list(color)+[1]),('Metallic',metal),('Roughness',roughness)]:
                if line.startswith('  '+field+':'): material[j]='  '+field+': '+dump(v)
        if m=='Sea':
            material[27]='      Image: Surface/Capillary.png'
            material[1]='  Version: 4'
            material.insert(3,'  SpecularFactor: 0.52')
        if m in ('Grey','Black','White'):
            material[1]='  Version: 4'
            material.insert(3,'  SpecularFactor: 0')
        if m in ('Oolite','Ash','Shell','Bronze','Copper'):
            stone=m not in ('Bronze','Copper')
            material[15]='      Image: Surface/'+('Travertine' if stone else 'Brushed')+'.png'
            material[21]='      Image: Surface/Finish.png'
        digest=write(mat,'\n'.join(material)+'\n')
        mats.append(dict(ID=key(ident),Source=digest,Output=mat,AcceptedHash=digest,SourceKey=m))
        write(model,dump(dict(Mesh=dict(Version=1,ID=key(meshId),Name=m,Import=name+'/Import.himport',Slots=[dict(ID=key(slot),Name=m,Material=mat)]))))
        dg=write(geometry,g.encode(meshId,slot))
        meshes.append(dict(ID=key(meshId),Source=dg,Output=model,Geometry=geometry,GeometryHash=dg,
            SourceKey=m,Slots=[dict(ID=key(slot),Source=digest,Material=mat,SourceKey=m)]))
        nodes.append(dict(ID=key(node),Source=dg,SourceKey=m))
        item=dict(MeshRendererComponent=dict(Version=1,Mesh=model,Materials=[]))
        scene+=entity(i+4,m,**item)
        prefab+=entity(node,m,parent=3,order=i,**item)
    pf=name+'/Kit.hprefab';ph=write(pf,prefab)
    write(name+'/Import.himport',dump(dict(Import=dict(Version=1,Recipe='StaticMesh_v1',Producer='Hazel.Headland.v1',SourceNotice=notice,
        ID=key(1),Generation=key(2),PrefabRoot=key(3),Source=source,SourceHash=src,Scene=-1,Prefab=pf,PrefabSource=ph,
        PrefabAcceptedHash=ph,Materials=mats,Meshes=meshes,Nodes=nodes))))
    write('Scenes/'+name+'.hazel',scene)
    print(name,len(parts),'meshes',sum(len(g.index)//3 for g in parts.values()),'triangles')
    parts.clear()

def surface():
    import zlib
    rs=random.Random(781)
    n=384
    bands=[(k,[rs.random()-.5 for _ in range(k*k)]) for k in (4,12,24,64,192)]
    def octave(x,y,k,field):
        u=x*k/n;v=y*k/n
        i=int(u);j=int(v);u-=i;v-=j
        def row(r): return (1-u)*field[(r%k)*k+i]+u*field[(r%k)*k+(i+1)%k]
        return row(j)*(1-v)+row(j+1)*v
    def png(name,data):
        def chunk(key,v):return struct.pack('>I',len(v))+key+v+struct.pack('>I',zlib.crc32(key+v))
        write('Surface/'+name+'.png',b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',n,n,8,2,0,0,0))+chunk(b'IDAT',zlib.compress(data,8))+chunk(b'IEND',b''))
    a,b,c=bytearray(),bytearray(),bytearray()
    for y in range(n):
        a.append(0);b.append(0);c.append(0)
        brush=rs.uniform(-18,18)
        for x in range(n):
            u,v,w,m,q=(octave(x,y,*p) for p in bands)
            l=.43*u+.23*v+.18*w+.24*m+.3*q
            veins=abs(sin(y*2*pi*5/n+7*u+2*v+w+.4*q))
            grain=rs.uniform(-7,7)
            pore=rs.uniform(28,76) if rs.random()<.018 else 0
            tint=int(max(108,min(255,226+65*l-12*exp(-55*veins*veins)+grain-pore)))
            a.extend((tint,tint,min(255,tint+3)))
            b.extend((0,int(max(90,min(255,209+84*l+grain*3))),255))
            t=int(min(255,223+brush+grain+16*v))
            c.extend((t,t,t))
    png('Travertine',a);png('Finish',b);png('Brushed',c)
    # Tileable slope field. The height derivative determines the normal,
    # without a solar direction, baked glint, alpha or animated wave shader.
    waves=[(1,5,.012),(3,7,.019),(-2,13,.023),(4,11,.015),(7,15,.017),
           (9,26,.019),(-8,35,.021),(-19,36,.014),(3,42,.014),(-21,57,.018),
           (11,67,.016),(-5,78,.021),(1,105,.011),(32,91,.014),(23,129,.013),
           (61,133,.014),(-33,112,.011),(-77,108,.012),(117,63,.009)]
    normal=bytearray()
    for j in range(n):
        normal.append(0)
        row=[(2*pi*b*j/n+2*pi*k/len(waves),2*pi*a/n,
              strength*a/sqrt(a*a+b*b),strength*b/sqrt(a*a+b*b))
              for k,(a,b,strength) in enumerate(waves)]
        for i in range(n):
            x=0.; y=0.
            for phase,freq,u,v in row:
                s=sin(phase+i*freq)
                x+=s*u; y+=s*v
            normal.extend(round(127.5*(1+w)) for w in unit((x,y,1.)))
    png('Capillary',normal)
surface()
layout();emit('Meridian')
court();emit('Court',True)
for p in ('Native/Environment_v1','Prepared/BRDF'):
    shutil.copytree(root/'Hazel/Resources/Templates'/p,assets/p)
(dest/'Headland.hproj').write_text('''Project:
  Version: 1
  NewSceneDefaults:
    Projection: Perspective
    Navigation: Orbit
    Presentation:
      Mode: SceneReferred
      Exposure: 0
      Background: [0, 0, 0, 1]
  ScriptProject: Headland
  AuthoringVersion: 1
  Name: Headland Observatory
  StartScene: Scenes/Meridian.hazel
  AssetDirectory: Assets
  ScriptModulePath: Scripts/Binaries/Headland.dll
''')
(dest/'NOTICE.txt').write_text('Original procedural Headland and Court assets, generated by examples/Headland/generate.py. Neutral environment and material schema from Hazel native templates. Apache-2.0. See LICENSE.\n')
shutil.copy2(root/'LICENSE',dest/'LICENSE')
