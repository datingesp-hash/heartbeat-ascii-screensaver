#!/usr/bin/env python3
"""Genera el árbol de vasos (trazado a mano sobre assets/heart.png, 1254 px) como código GLSL.
Cada vaso es una polilínea desde el origen de la sangre; s = recorrido acumulado (en uv)."""
W = 1254.0
# (radio px, grande?, s inicial px o nombre del vaso padre + índice de punto, puntos)
V = {}
def v(name, r, pts, big=0, parent=None):
    V[name] = dict(r=r, pts=pts, big=big, parent=parent)

# coronarias: nacen en la raíz de la aorta
v('circ',  9, [(700,545),(660,560),(610,570),(560,580),(510,595),(470,605),(430,620),(380,635),(330,670),(300,700)])
v('lad1',  8, [(470,605),(465,650),(475,700),(490,750),(520,790),(540,840),(550,880)], parent=('circ',5))
v('lad2',  7, [(430,620),(410,660),(400,710),(405,760),(410,800)], parent=('circ',6))
v('lad3',  7, [(380,635),(350,680),(330,720),(320,780),(330,840)], parent=('circ',7))
v('rca',  10, [(700,545),(760,540),(830,550),(820,620),(820,680),(805,710),(790,750),(775,800),(760,850),(740,900),(720,960),(700,1020),(680,1070)])
v('rcaL',  7, [(805,710),(760,720),(710,740),(660,760),(610,790)], parent=('rca',5))
v('rcaL2', 7, [(775,800),(730,830),(690,860),(650,890)], parent=('rca',7))
v('rcaR',  7, [(815,720),(840,760),(860,800),(870,850),(890,880),(910,900)], parent=('rca',5))
v('rcaR2', 6, [(800,800),(830,840),(850,900),(860,960)], parent=('rca',7))
# vasos grandes (solo la sangre del centro; el dibujo pone la pared)
v('aorta', 40, [(610,540),(600,450),(610,370),(650,300),(720,280),(790,290),(840,330),(860,380)], big=1)
v('brach', 24, [(660,290),(665,180),(662,50)], big=1, parent=('aorta',3))
v('subcl', 20, [(740,280),(765,200),(790,120)], big=1, parent=('aorta',4))
v('vcs',   26, [(550,330),(510,200),(475,90)], big=1)
v('pipeL', 18, [(510,250),(450,230),(340,210)], big=1)
v('pulmR', 22, [(730,420),(830,390),(900,380),(960,430),(1040,470)], big=1)
v('pulmR3',18, [(830,390),(920,378),(1000,375)], big=1, parent=('pulmR',1))
v('pulmR2',16, [(900,380),(980,540),(1040,550)], big=1, parent=('pulmR',2))

import math
def cum(pts, s0):
    out=[s0]
    for a,b in zip(pts,pts[1:]): out.append(out[-1]+math.dist(a,b))
    return out
S={}
for name,d in V.items():
    s0=0.0
    if d['parent']:
        pn,pi=d['parent']; s0=S[pn][pi]
    S[name]=cum(d['pts'],s0)
segs=[]
for name,d in V.items():
    p=d['pts']; s=S[name]
    for i in range(len(p)-1):
        segs.append((p[i][0]/W,p[i][1]/W,p[i+1][0]/W,p[i+1][1]/W,s[i]/W,s[i+1]/W,d['r']/W,d['big']))
f=lambda x:('%.4f'%x)
n=len(segs)
print('const int NSEG=%d;'%n)
print('const vec4 SA[%d]=vec4[%d](%s);'%(n,n,','.join('vec4(%s,%s,%s,%s)'%tuple(map(f,s[:4])) for s in segs)))
print('const vec4 SB[%d]=vec4[%d](%s);'%(n,n,','.join('vec4(%s,%s,%s,%s)'%tuple(map(f,s[4:])) for s in segs)))
