# GhostBuddy - gera caixa.stl e tampa-display(-impressao).stl
# Uso: pip install manifold3d trimesh shapely matplotlib numpy
#      python3 case.py <pasta_saida> [original|rosto.json] [TEXTO]
import sys,json,numpy as np,trimesh,manifold3d as mf
from shapely.geometry import Polygon,box
from shapely.geometry.polygon import orient
from shapely.ops import unary_union
from shapely import affinity
from matplotlib.textpath import TextPath
from matplotlib.font_manager import FontProperties
OUT=sys.argv[1]; FACE=sys.argv[2] if len(sys.argv)>2 else 'original'; TEXT=sys.argv[3] if len(sys.argv)>3 else 'GhostBuddy'
M=mf.Manifold; CS=mf.CrossSection
def cube(x0,x1,y0,y1,z0,z1): return M.cube([x1-x0,y1-y0,z1-z0]).translate([x0,y0,z0])
def rrect(w,d,r): return CS.square([w-2*r,d-2*r],center=True).offset(r,mf.JoinType.Round,quality=48)
def cs_from_poly(g):
    out=None
    for p in (g.geoms if hasattr(g,'geoms') else [g]):
        if p.area<0.05: continue
        p=orient(p,1.0)
        c=CS([np.array(p.exterior.coords)[:-1].tolist()]+[np.array(i.coords)[:-1].tolist() for i in p.interiors])
        out=c if out is None else out+c
    return out
def tm(m): o=m.to_mesh(); return trimesh.Trimesh(o.vert_properties[:,:3],o.tri_verts)
L,Wd,T=64.0,46.0,2.0; IL,IW=L-2*T,Wd-2*T; HT=30.0      # tray height (walls top)
FL=2.0
# ESP32 flat, USB at -x
BL,BW=51.45,28.33; BX0=-IL/2+1.0; BX1=BX0+BL; BZ=FL+9.0; BT=1.6
# OLED under lid
# Display OLED 0,96" (SSD1306, placa 27,3 x 27,8 mm). Pinos do lado +y (entrada dos trilhos).
# Area ativa 21,7 x 10,9 mm, deslocada ~2,5 mm pro lado dos pinos.
OW,OH,GT,PT=27.3+0.5,27.8+0.4,1.6,1.2; WIN_W,WIN_H=23.0,12.4; WIN_YOFF=0.0; MY=-2.5   # placa deslocada pra area acesa ficar no centro da tampa
# ---------- tray
tray=M.extrude(rrect(L,Wd,4),HT)-M.extrude(rrect(IL,IW,2),HT).translate([0,0,FL])
BS=6.0
for sx in (-1,1):
    for sy in (-1,1):
        bx=sx*(IL/2-BS/2); by=sy*(IW/2-BS/2)
        tray=tray+cube(bx-BS/2,bx+BS/2,by-BS/2,by+BS/2,0,HT)-M.cylinder(14,1.25,1.25,32).translate([bx,by,HT-13.5])
# board cradles at both ends: ledge posts + fences
for (x0,x1) in [(BX0,BX0+5.5),(BX1-5.5,BX1)]:
    for sy in (-1,1):
        y0,y1=sorted([sy*8.5,sy*(BW/2+2.0)])
        post=cube(x0,x1,y0,y1,0,BZ)
        fence=cube(x0,x1,*sorted([sy*(BW/2+0.3),sy*(BW/2+2.0)]),BZ,BZ+BT+1.5)
        tray=tray+post+fence
tray=tray+cube(BX1+0.3,BX1+2.0,-8,8,0,BZ+BT+1.5)          # end fence (antenna side)
# USB opening (-x wall), centered on connector
UZ=BZ+BT+1.5
tray=tray-cube(-L/2-1,-IL/2+0.5,-6.5,6.5,UZ-4.5,UZ+4.5)
# front face (-y wall)
if FACE=='original':
    from shapely.geometry import Point
    e1=affinity.scale(Point(-8,3.5).buffer(3.2,64),1.0,1.3); e2=affinity.scale(Point(8,3.5).buffer(3.2,64),1.0,1.3)
    # sorriso em D: topo reto (vira ponte na impressao, sem ilha flutuando)
    smile=Point(0,-3.2).buffer(9.5,128).intersection(box(-12,-20,12,-3.2))
    fang=Polygon([(-4.5,-8.6),(-2.6,-8.6),(-3.55,-11.0)]).union(Polygon([(2.6,-8.6),(4.5,-8.6),(3.55,-11.0)]))
    fg=unary_union([e1,e2,smile.difference(fang.buffer(0.01))])
    fg=unary_union([e1,e2,smile])
    fg=fg.buffer(0)
    FW=fg.bounds[2]-fg.bounds[0]; s=1; y0,y1=fg.bounds[1],fg.bounds[3]
    fg=affinity.translate(fg,0,-(y0+y1)/2)
else:
    d=json.load(open(FACE)); eyes=[Polygon(e) for e in d['eyes']]; teeth=[Polygon(t) for t in d['teeth']]
    allp=eyes+teeth; x0=min(p.bounds[0] for p in allp);x1=max(p.bounds[2] for p in allp);y0=min(p.bounds[1] for p in allp);y1=max(p.bounds[3] for p in allp)
    FW=30.0; s=FW/(x1-x0)
    def tf(p): p=affinity.translate(p,-(x0+x1)/2,-(y0+y1)/2); return affinity.scale(p,s,-s,origin=(0,0))
    fg=unary_union([tf(p) for p in eyes]+[tf(p).buffer(-0.7,join_style=2) for p in teeth])
tray=tray-M.extrude(cs_from_poly(fg),10).transform([[1,0,0,0],[0,0,1,-Wd/2-3],[0,1,0,HT/2+0.5]])
print('rosto',FW,'x',round((y1-y0)*s,1))
# back text stencil (+y wall), readable from behind
tp=TextPath((0,0),TEXT,size=10,prop=FontProperties(family='DejaVu Sans',weight='bold'))
g=Polygon()
for p in sorted([Polygon(p) for p in tp.to_polygons() if len(p)>2],key=lambda p:-p.area): g=g.symmetric_difference(p.buffer(0))
gx0,gy0,gx1,gy1=g.bounds; ts=44.0/(gx1-gx0)
g=affinity.scale(affinity.translate(g,-(gx0+gx1)/2,-(gy0+gy1)/2),ts,ts,origin=(0,0)); TH=g.bounds[3]-g.bounds[1]
br=[box(Polygon(h).centroid.x-0.6,-TH,Polygon(h).centroid.x+0.6,TH) for p in (g.geoms if hasattr(g,'geoms') else [g]) for h in p.interiors]
# (gravado: nao precisa das pontes de estencil)
# from behind, viewer looks -y: right = -x  => text x -> world -x
# texto gravado 1 mm (nao vazado): sem ilhas flutuando dentro das letras
TXT_D=1.0
tray=tray-M.extrude(cs_from_poly(g),3+TXT_D).transform([[-1,0,0,0],[0,0,-1,Wd/2+3],[0,1,0,HT/2+1]])
print('texto 44 x',round(TH,1))
# ---------- lid (modelled top-up; lid top at z=0..T, underside at z=0)
lid=M.extrude(rrect(L,Wd,4),T)
lid=lid+(M.extrude(rrect(IL-0.4,IW-0.4,1.8),1.5).translate([0,0,-1.5])-M.extrude(rrect(IL-3.4,IW-3.4,1.0),2).translate([0,0,-1.8]))
for sx in (-1,1):
    for sy in (-1,1):
        bx=sx*(IL/2-BS/2); by=sy*(IW/2-BS/2)
        lid=lid-M.cylinder(10,1.7,1.7,32).translate([bx,by,-5])-M.cylinder(1.7,1.7,3.3,32).translate([bx,by,T-1.69])
        lid=lid-cube(bx-BS/2-0.3,bx+BS/2+0.3,by-BS/2-0.3,by+BS/2+0.3,-2,0)   # clear bosses for registration ring
# window + bevel
lid=lid-M.extrude(rrect(WIN_W,WIN_H,1.5),10).translate([0,WIN_YOFF,-5])
lid=lid-M.batch_hull([M.extrude(rrect(WIN_W,WIN_H,1.5),0.01).translate([0,WIN_YOFF,T*0.4]),M.extrude(rrect(WIN_W+3,WIN_H+3,2.5),0.01).translate([0,WIN_YOFF,T+0.01])])
# OLED rails under lid: along y, holding x edges; slide in from +y
for sx in (-1,1):
    xi,xo=sx*(OW/2+0.25),sx*(OW/2+2.3)
    rail=cube(min(xi,xo),max(xi,xo),(MY-OH/2)-2.2,(MY+OH/2),-(GT+PT+0.25)-1.6,0)
    lip=M.batch_hull([cube(min(sx*(OW/2-1.2),xi),max(sx*(OW/2-1.2),xi),(MY-OH/2)-2.2,(MY+OH/2),-(GT+PT+0.25)-0.01,-(GT+PT+0.25)),
                      cube(min(sx*(OW/2+0.25),xi),max(sx*(OW/2+0.25),xi),(MY-OH/2)-2.2,(MY+OH/2),-(GT+PT+0.25)-1.6,-(GT+PT+0.25)-1.59)])
    lid=lid+rail+lip
lid=lid+cube(-OW/2-2.3,OW/2+2.3,(MY-OH/2)-2.2,(MY-OH/2)-0.2,-(GT+PT+0.25)-1.6,0)   # end stop (-y)
# lid ring vs rails clash -> fine (rails inside ring)
T_=tm(tray); Lm=tm(lid)
print('tray',T_.is_watertight,len(T_.split(only_watertight=False)),T_.bounds.round(1).tolist())
print('lid',Lm.is_watertight,len(Lm.split(only_watertight=False)),Lm.bounds.round(1).tolist())
T_.export(OUT+'/caixa.stl'); Lm.export(OUT+'/tampa-display.stl')
# lid for printing: flipped top-down
Lp=Lm.copy(); Lp.apply_transform(trimesh.transformations.rotation_matrix(np.pi,[1,0,0])); Lp.apply_translation([0,0,-Lp.bounds[0][2]]); Lp.export(OUT+'/tampa-display-impressao.stl')
