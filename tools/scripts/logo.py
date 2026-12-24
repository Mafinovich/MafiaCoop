"""The logo: MAFIA traced from the original, COOP drawn in the same hand. Writes assets/logo.svg, launcher/Logo.xaml and
launcher/assets/icon.ico (needs Pillow and Edge): python tools/scripts/logo.py"""
import math
D='#CBDAE2'; L='#DFEBF3'; S='#D8E4E9'
W=[];F=[]   # white shapes, facets
def w(d): W.append(d)
def f(c,d): F.append((c,d))
# --- MAFIA, traced from the original (3x its pixels)
w('M36 22H180C212 52 238 98 248 142C260 98 288 50 320 22H461V501H352V142C324 165 306 208 304 240V501H194V240C192 208 174 165 146 142V501H36Z')
f(S,'M144 55L180 26C212 55 238 100 248 142V266C236 190 200 105 144 55Z'); f('#DFE6EE','M409 52L461 22V501L409 451Z')
for a,b,c in ((36,94,146),(194,249,304),(352,409,461)): f(L,f'M{a+4} 497L{b} 451L{c-4} 497Z')
def A(x):
    t=lambda s:s
    X=lambda v:v+x
    w(f'M{X(604)} 22H{X(693)}C{X(748)} 92 {X(777)} 225 {X(777)} 310V501H{X(673)}V426H{X(621)}V501H{X(517)}V310C{X(517)} 225 {X(548)} 92 {X(604)} 22ZM{X(647)} 125C{X(630)} 180 {X(622)} 262 {X(621)} 334H{X(673)}C{X(671)} 262 {X(663)} 180 {X(647)} 125Z')
    f(D,f'M{X(630)} 62L{X(647)} 125C{X(630)} 180 {X(622)} 262 {X(621)} 334L{X(569)} 376C{X(569)} 240 {X(590)} 150 {X(630)} 62Z')
    f(D,f'M{X(665)} 46L{X(693)} 26C{X(748)} 95 {X(777)} 225 {X(777)} 310V501L{X(728)} 451V310C{X(728)} 215 {X(706)} 120 {X(665)} 46Z')
    f(L,f'M{X(569)} 380H{X(718)}L{X(673)} 424H{X(621)}Z'); f('#D2E0E8',f'M{X(569)} 380L{X(621)} 424V501L{X(569)} 451Z')
    f(L,f'M{X(521)} 497L{X(569)} 451L{X(617)} 497Z'); f(L,f'M{X(677)} 497L{X(728)} 451L{X(773)} 497Z')
A(0)
w('M832 22H1044V113H937V196H1039V286H937V501H832Z')
f(D,'M887 70L937 112V196L887 240Z'); f('#D2E0E8','M887 240L937 286V501L887 451Z'); f(L,'M836 497L887 451L933 497Z'); f(L,'M1003 68L1044 26V110Z'); f(L,'M995 243L1035 202V282Z')
w('M1080 22H1186V501H1080Z'); f('#CFDCE2','M1136 76L1186 26V501L1136 451Z'); f(L,'M1084 497L1136 451L1182 497Z')
A(721)
# --- CO-OP in the same hand, under the line: 105-110 stems, a ridge along the middle, shade on what faces right
Y=580; T,B=22+Y,501+Y; CY=(T+B)/2; ST=107
def quarter(hw,hh,flat,k,n=26):
    """right-hand top quarter: (dx,dy) from the end of the flat top to the side"""
    r=[]
    for i in range(n+1):
        a=math.pi/2*i/n; r.append((flat+(hw-flat)*math.sin(a)**.92, -hh+k*(1-math.cos(a))))
    return r
def ring(cx,W2):
    out=[]
    for d in (0,ST/2,ST):
        fl=max(46-d*.42,3); hh=239.5-d*.86; k=168-d*.35
        out.append(quarter(W2-d,hh,fl,k))
    return out
def pt(cx,q,sx,sy): return [(cx+sx*x,CY+sy*y) for x,y in q]   # sy=1: top
P=lambda ps:'M'+'L'.join(f'{x:.1f} {y:.1f}' for x,y in ps)+'Z'
def O(cx,W2,op=None):
    o,m,i=ring(cx,W2)
    loop=lambda q: pt(cx,q,1,1)+pt(cx,q,1,-1)[::-1]+pt(cx,q,-1,-1)+pt(cx,q,-1,1)[::-1]
    a0,b0=op or (0,0)
    def cut(q,y,up):
        r=[]
        for p,n_ in zip(q,q[1:]+[None]):
            r.append(p)
            if n_ and ((n_[1]>=y) if up else (n_[1]<=y)):
                t=(y-p[1])/(n_[1]-p[1]) if n_[1]!=p[1] else 0; r.append((p[0]+t*(n_[0]-p[0]),y)); return r
        r.append((q[-1][0],y)); return r
    n=9
    if not op:
        w(P(loop(o))+P(loop(i)))
        to,tm=pt(cx,o,1,1)[n-5:],pt(cx,m,1,1)[n:]; bo,bm=pt(cx,o,1,-1)[n:],pt(cx,m,1,-1)[n:]
        f(D,P(to+bo[::-1]+bm+tm[::-1]))
    else:
        OT,IT=cut(pt(cx,o,1,1),a0,1),cut(pt(cx,i,1,1),a0,1); OB,IB=cut(pt(cx,o,1,-1),b0,0),cut(pt(cx,i,1,-1),b0,0)
        w(P(OT[::-1]+pt(cx,o,-1,1)+pt(cx,o,-1,-1)[::-1]+OB+IB[::-1]+pt(cx,i,-1,-1)+pt(cx,i,-1,1)[::-1]+IT))
        MT=cut(pt(cx,m,1,1),a0-48,1); MB=cut(pt(cx,m,1,-1),b0+48,0)
        f(D,P(OT[n-5:]+MT[n:][::-1])); f(L,P([(IT[-1][0]+4,a0-4),MT[-1],(OT[-1][0]-4,a0-4)]))
        f(D,P(OB[n:]+MB[n:][::-1]))
    # the inner side of the left stem faces right
    ti,tm2=pt(cx,i,-1,1)[n-3:],pt(cx,m,-1,1)[n:]; bi,bm2=pt(cx,i,-1,-1)[n-3:],pt(cx,m,-1,-1)[n:]
    f(D,P(ti+bi[::-1]+bm2+tm2[::-1]))
    # the foot faces down
    f(L,P(pt(cx,o,-1,-1)[n:0:-1]+pt(cx,o,1,-1)[:n+1]+pt(cx,m,1,-1)[:n+1][::-1]+pt(cx,m,-1,-1)[:n+1]))
def Pp(x):
    # outer bowl
    cx=x+150; hw=133; top=T; bot=T+300; c=(top+bot)/2
    def bowl(d):
        fl=30-d*.2; hh=(bot-top)/2-d*.86; k=128-d*.55
        q=quarter(hw-d,hh,fl,k); return [(cx+a,c+b) for a,b in q],[(cx+a,c-b) for a,b in q]
    ot,ob=bowl(0); mt,mb=bowl(ST/2); it,ib=bowl(ST)
    xi=x+ST
    w(P([(x,T)]+ot+ob[::-1]+[(xi,bot),(xi,B),(x,B)])+P([(xi,it[0][1])]+it+ib[::-1]+[(xi,ib[0][1])]))
    n=9
    f(D,P(ot[n-5:]+ob[n:][::-1]+mb[n:]+mt[n:][::-1]))
    xm=x+ST/2-2
    f(D,P([(xm,T+48),(xi,it[0][1]),(xi,ib[0][1]),(xm,mb[0][1])]))
    f('#D2E0E8',P([(xm,mb[0][1]),(xi,bot),(xi,B),(xm,B-50)])); f(L,P([(x+4,B-4),(xm,B-50),(xi-4,B-4)]))
    f(L,P([(xm,mb[0][1]),(xi,bot)]+ob[:n+1]+mb[:n+1][::-1]))
nW,nF=len(W),len(F)   # what comes after belongs to COOP
hw=141; g=54.5; x=0
O(x+hw,hw,(T+176,B-176)); x+=2*hw+g
O(x+hw,hw); x+=2*hw+g
O(x+hw,hw); x+=2*hw+g
Pp(x); full=x+283
K=.82; TX=767.5-full*K/2; TY=585-(T-11/K)*K
def svg():
    sh=lambda ds:''.join(f'<path d="{d}"/>' for d in ds); fc=lambda fs:''.join(f'<path d="{d}" fill="{c}"/>' for c,d in fs)
    m=f'transform="translate({TX:.1f} {TY:.1f}) scale({K})"'
    black=f'<g stroke-width="22">{sh(W[:nW])}</g><g {m} stroke-width="{22/K:.1f}">{sh(W[nW:])}</g>'
    return f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1536 1024">
<defs><filter id="s" x="-5%" y="-5%" width="110%" height="112%"><feGaussianBlur stdDeviation="9"/></filter></defs>
<g transform="translate(4 12)" fill="#000" fill-rule="evenodd" stroke="#000" opacity=".45" filter="url(#s)">{black}<path d="M25 537H1510V553H25Z"/></g>
<g fill="#000" fill-rule="evenodd" stroke="#000" stroke-miterlimit="3">{black}</g>
<g fill="#FFF" fill-rule="evenodd">{sh(W[:nW])}<g {m}>{sh(W[nW:])}</g></g>
{fc(F[:nF])}<g {m}>{fc(F[nF:])}</g>
<rect x="25" y="537" width="1485" height="16" rx="3" fill="#EE2024"/>
</svg>'''

def xaml():
    """the same drawing for WPF; its shadow is an effect of the window"""
    pen=lambda w:f'<GeometryDrawing.Pen><Pen Brush="Black" Thickness="{w}" MiterLimit="3"/></GeometryDrawing.Pen>'
    one=lambda ds:''.join(ds)
    def group(ws,fs,w):
        return (f'<GeometryDrawing Brush="Black" Geometry="{one(ws)}">{pen(w)}</GeometryDrawing>'
            f'<GeometryDrawing Brush="White" Geometry="{one(ws)}"/>'+''.join(f'<GeometryDrawing Brush="{c}" Geometry="{d}"/>' for c,d in fs))
    m=f'{K},0,0,{K},{TX:.1f},{TY:.1f}'
    return f'''<ResourceDictionary xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml">
<!-- Made by tools/scripts/logo.py -->
<DrawingImage x:Key="Logo"><DrawingImage.Drawing><DrawingGroup>
<DrawingGroup>{group(W[:nW],F[:nF],22)}</DrawingGroup>
<DrawingGroup Transform="{m}">{group(W[nW:],F[nF:],round(22/K,1))}</DrawingGroup>
<GeometryDrawing Brush="#EE2024"><GeometryDrawing.Geometry><RectangleGeometry Rect="25,537,1485,16" RadiusX="3" RadiusY="3"/></GeometryDrawing.Geometry></GeometryDrawing>
</DrawingGroup></DrawingImage.Drawing></DrawingImage>
</ResourceDictionary>
'''
def icon(path):
    """the M over the red line"""
    import subprocess,tempfile,os
    from PIL import Image
    d=tempfile.mkdtemp(); M=W[0]; fs=''.join(f'<path d="{p}" fill="{c}"/>' for c,p in F[:5])
    svg=f'''<svg xmlns="http://www.w3.org/2000/svg" width="256" height="256" viewBox="-41 -10 580 580"><rect x="-41" y="-10" width="580" height="580" fill="#0D0F11"/>
<path d="{M}" fill="#FFF"/>{fs}<rect x="36" y="526" width="425" height="26" fill="#EE2024"/></svg>'''
    open(d+'/i.html','w').write('<body style="margin:0">'+svg)
    subprocess.run([r'C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe','--headless=new','--disable-gpu','--hide-scrollbars','--window-size=600,600',f'--user-data-dir={d}/e',f'--screenshot={d}/i.png','file:///'+d.replace(os.sep,'/')+'/i.html'],capture_output=True,timeout=60)
    Image.open(d+'/i.png').crop((0,0,256,256)).convert('RGBA').save(path,bitmap_format='bmp',sizes=[(n,n) for n in (16,20,24,32,40,48,64,128,256)])
if __name__=='__main__':
    import os
    root=os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    open(root+'/assets/logo.svg','w',newline='\n').write(svg())
    open(root+'/launcher/Logo.xaml','w',newline='\n').write(xaml())
    icon(root+'/launcher/assets/icon.ico')
