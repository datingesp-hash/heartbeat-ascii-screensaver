#version 300 es
precision highp float;
uniform float uT,uPeriod,uSpeed,uHeartOn,uR,uTilt,uHasImg,uVes;
uniform float uOpen,uOpenT,uLen,uWrong,uLock; // desgarro (0..1), segundos desde que empezó, caracteres, segundos desde el fallo, modo contraseña
uniform vec2 uOrigin,uCell,uShift,uHeart;
uniform sampler2D uImg;
uniform float uFloor,uClock,uClkH,uClkF,uClkBack,uClkPrev;uniform vec2 uClkO,uClkW;uniform vec3 uClkS;uniform vec4 uClkC[5];uniform vec3 uDrip[15];
uniform sampler2D uClk;
out vec4 o;
float hash(vec2 p){p=fract(p*vec2(123.34,456.21));p+=dot(p,p+45.32);return fract(p.x*p.y);}
float noise(vec2 p){vec2 i=floor(p),f=fract(p);vec2 u=f*f*(3.-2.*f);
  return mix(mix(hash(i),hash(i+vec2(1,0)),u.x),mix(hash(i+vec2(0,1)),hash(i+vec2(1,1)),u.x),u.y);}
float fbm(vec2 p){float s=0.,a=.5;for(int i=0;i<4;i++){s+=a*noise(p);p=p*2.03+vec2(1.7,9.2);a*=.5;}return s/.9375;}
#include "vessels"
mat2 rot(float a){float c=cos(a),s=sin(a);return mat2(c,-s,s,c);}

// ---- el corazón en q (unidades de uR, ejes de pantalla, y hacia abajo). Devuelve -1 si ahí no hay corazón.
float heartAt(vec2 q,float t,float ph,float beat,float blood,out vec3 hc){
  hc=vec3(0.);
  vec2 uv=rot(uTilt)*q*.5+.5;
  if(any(lessThan(uv,vec2(0.)))||any(greaterThan(uv,vec2(1.))))return -1.;
  float v=textureLod(uImg,uv,3.).r;
  if(v<=.05)return -1.;
  vec3 Lt=normalize(vec3(rot(uTilt)*vec2(-.55,-.7),.6)); // luz desde arriba a la izquierda de la pantalla
  // base: el dibujo con relieve suave (formas grandes) y contorno claro
  float e=1./150.;
  vec2 ex=vec2(e,0.),ey=vec2(0.,e);
  vec2 gc=vec2(textureLod(uImg,uv+ex,6.).r-textureLod(uImg,uv-ex,6.).r,textureLod(uImg,uv+ey,6.).r-textureLod(uImg,uv-ey,6.).r);
  vec3 nr=normalize(vec3(-gc*8.,1.));
  float dif=max(dot(nr,Lt),0.),spec=pow(max(dot(reflect(-Lt,nr),vec3(0,0,1)),0.),14.);
  float hv=pow(smoothstep(.05,.6,v),.8);
  float m=textureLod(uImg,uv,4.5).r;
  float rim=smoothstep(.12,.3,m)*(1.-smoothstep(.3,.5,m));
  float Ih=hv*(.42+.72*dif)*(.9+.12*beat)+spec*hv*.35+rim*.35+blood*hv*.4;
  hc=mix(vec3(.32,0.,.05),vec3(1.,.05,.08),clamp(dif*1.1,0.,1.));
  hc=mix(hc,vec3(1.,.5,.42),clamp(spec*hv,0.,1.)*.7);
  hc=mix(hc,vec3(1.,.42,.25),clamp(blood*hv,0.,1.)*.4);
  // vasos trazados sobre el dibujo: vd = distancia relativa al radio, vs = recorrido desde la raíz
  float vd=1e9,vs=0.,vbig=0.;vec2 vn=vec2(0.);
  for(int i=0;i<NSEG;i++){
    if(uVes<.5)break;
    vec4 A=SA[i],B=SB[i];
    vec2 pa=uv-A.xy,ba=A.zw-A.xy;
    float h=clamp(dot(pa,ba)/dot(ba,ba),0.,1.);
    vec2 off=pa-ba*h;float c=length(off);
    float qn=c/(B.z*(B.w>.5?1.:1.9));
    if(qn<vd){vd=qn;vs=mix(B.x,B.y,h);vbig=B.w;vn=off/max(c,1e-6);}
  }
  // sangre: un chorro en cada latido y pulsos que avanzan por el vaso
  float pul=smoothstep(.2,1.,sin(vs*55.-t*5.));
  float eject=exp(-pow((vs-(ph-.04)*.9)*16.,2.));
  float fl=clamp(pul*(.55+.45*beat)+eject*1.6,0.,1.);
  vec3 BLOOD=vec3(.5,0.,.02);
  if(vbig<.5){
    if(vd<1.){
      float nz=sqrt(1.-vd*vd);
      vec3 n=vec3(vn*vd,nz);
      float wd=max(dot(n,Lt),0.),ws=pow(max(dot(reflect(-Lt,n),vec3(0,0,1)),0.),10.);
      float core=1.-smoothstep(.25,.7,vd);
      float bl=core*fl;
      Ih=mix(.62+.4*wd+.4*ws,1.,bl);
      hc=mix(mix(vec3(.9,.12,.12),vec3(1.,.42,.36),wd),BLOOD,bl);
      hc=mix(hc,vec3(1.,.6,.5),ws*(1.-bl)*.7);
    } else if(vd<2.1){
      Ih*=.08+.92*smoothstep(1.,2.1,vd); // sombra al pie del vaso: lo levanta
    }
  } else if(vd<.7){
    float bl=(1.-smoothstep(.15,.7,vd))*fl;
    Ih=mix(Ih,1.,bl*.9);hc=mix(hc,BLOOD,bl);
  }
  return Ih;
}
float imgAt(vec2 q,float lod){vec2 uv=rot(uTilt)*q*.5+.5;
  if(any(lessThan(uv,vec2(0.)))||any(greaterThan(uv,vec2(1.))))return 0.;return textureLod(uImg,uv,lod).r;}
// línea del desgarro (vertical en pantalla, irregular)
float crack(float y){return .06*(fbm(vec2(y*4.,7.3))-.5)*2.+.022*sin(y*29.)+.012*abs(sin(y*71.+1.))-.006;}

// transformación de cada mitad (de su sitio original a la pantalla) mientras se abre
float gSep,gAng;vec2 gPiv;
vec2 fwdL(vec2 p){return rot(gAng)*(p-gPiv)+gPiv-vec2(gSep,0.);}
vec2 fwdR(vec2 p){return rot(-gAng)*(p-gPiv)+gPiv+vec2(gSep,0.);}
// carne desgarrada: u = posición a lo ancho (-1 arriba .. 1 abajo), a = a lo largo
void flesh(vec2 q,float u,float a,float t,inout float I,inout vec3 col){
  float nz=sqrt(max(1.-u*u,0.));
  float f=noise(vec2(a*45.,u*3.)+q*vec2(20.,70.));
  float wet=smoothstep(.35,.8,-u)*nz;                    // brillo húmedo en la cara de arriba
  I=.32+.42*nz+.22*f+.35*wet;
  col=mix(vec3(.36,0.,.05),vec3(1.,.13,.11),clamp(nz*.7+f*.35,0.,1.));
  col=mix(col,vec3(1.,.52,.42),wet*.6);
  col=mix(col,vec3(.48,0.,.02),smoothstep(.35,.9,u)*.75); // sangre que se acumula abajo
}
// Gotas con física y al azar. Cada fuente gotea a su ritmo y en cada ciclo cambian el tamaño, el punto
// exacto, cuánto tarda en formarse, lo que resbala y lo que aguanta colgando (y a veces no gotea).
// Una gota: se forma colgando de la tira (con cuello) → se suelta y cae estirándose → si cae sobre el
// campo de contraseña salpica, resbala por encima temblando, baja por el lateral, cuelga de la esquina
// engordando y cae. Deja rastro de sangre sobre la caja que se va secando.
bool gBox;float gBoxTop,gBoxX,gPx,gNW,gBsc=1.;vec2 gCI;
const vec3 BL=vec3(.5,0.,.02);
void blob(vec2 q,vec2 c,vec2 rr,inout float I,inout vec3 col){
  vec2 d=(q-c)/rr;
  if(dot(d,d)<1.){I=max(I,.95);col=BL;}
}
void falling(vec2 q,vec2 c,float v,float r,inout float I,inout vec3 col){
  float el=1.+min(v*.55,.7);
  blob(q,c,vec2(r/sqrt(el),r*el),I,col);
  float tl=min(v*.05,.05);                                   // estela fina detrás
  if(abs(q.x-c.x)<r*.3&&q.y<c.y&&q.y>c.y-r*el-tl){I=max(I,.7);col=BL;}
}
// Gota que llega al suelo (borde de abajo del monitor): se aplasta temblando, salpica y deja un charco
// que se extiende y se seca antes de que acabe su ciclo. U = unidades por uR, cel = celda en esas unidades.
void splat(vec2 q,float x,float F,float ts,float rem,float r,vec2 hn,float U,vec2 cel,inout float I,inout vec3 col){
  float g=1.3*U;
  if(ts<.45)for(int i=0;i<4;i++){                             // salpicadura
    float a=(float(i)-1.5)*.62+(hash(hn+float(i)*.37)-.5)*.4;
    vec2 v=vec2(sin(a),-cos(a))*U*(.3+.25*hash(hn+float(i)+.5));
    vec2 pp=vec2(x,F)+v*ts+vec2(0.,.5*g*ts*ts-r*.3);
    if(pp.y<F)blob(q,pp,vec2(max(r*.3,cel.x*.8)),I,col);
  }
  rem=max(rem,.8);
  float dry=1.-smoothstep(rem*.45,rem*.97,ts);                // se seca antes de que vuelva a gotear
  if(dry<.05)return;
  vec3 pc=mix(BL,vec3(.3,0.,.02),1.-dry);
  if(ts<.07){                                                 // el golpe: se aplasta
    float k=ts/.07;
    blob(q,vec2(x,F-cel.y-r*mix(1.,.5,k)),vec2(r*mix(1.,1.8,k),r*mix(1.,.5,k)),I,col);
    return;
  }
  // charco: una sola línea de texto pegada al fondo que se extiende hacia los lados
  if(q.y<F-cel.y*1.5||q.y>=F-cel.y*.5)return;
  float sp=ts-.07,wob=sin(sp*20.)*exp(-sp*5.);
  float rx=max(r*(1.6+3.2*sqrt(min(sp,1.8)))*(1.+.1*wob),cel.x*1.5);
  rx*=1.+.22*(noise(vec2(sign(q.x-x)*3.+hn.x,hn.y))-.5);       // no se abre igual a cada lado
  float dx=abs(q.x-x)/rx;
  if(dx<1.){I=max(I,mix(.95,.45,dx*dx)*dry+.05);col=pc;}       // más fino en los bordes
}
// fm = modo suelo: solo dibuja (en I2/C2) los charcos; si no, todo menos los charcos.
void dropCore(vec2 q,vec2 p0,float seed,float t,bool fm,inout float I,inout vec3 col,inout float I2,inout vec3 C2){
  const float g=1.3;
  // El corazón se hincha con cada latido (q va escalado por gBsc). La gota, una vez suelta, cae en
  // coordenadas de pantalla fijas (sin escalar) y sus tiempos no dependen del latido: si no, salta
  // de sitio y da tirones con cada latido (justo cuando salen las ondas).
  vec2 qs=q;q*=gBsc;
  float px=gPx/gBsc,bT=gBoxTop*gBsc,bX=gBoxX*gBsc;
  bool over=gBox&&abs(p0.x)<bX+.02&&p0.y<bT-.03;
  float P0=(over?8.:3.2)+3.*hash(vec2(seed,1.)),qF=(uFloor-uHeart.y)/px;
  float P=P0+sqrt(2.*max(qF-(over?-bT:p0.y),0.)/g)+(over?1.5:2.5); // le da tiempo a caer y encharcar
  float off=hash(vec2(seed,2.));
  float n=floor(t/P+off),tau=fract(t/P+off)*P;
  vec2 hn=vec2(seed*1.7,n);
  if(hash(hn+.31)<.22)return;                                // este ciclo no gotea
  float r=.009+.008*hash(hn+.52);
  vec2 s0=p0+vec2((hash(hn+.73)-.5)*.05,0.);
  float wait=hash(hn+.94)*(over?1.2:P0*.45);                 // espera al azar
  tau-=wait;
  if(tau<0.)return;
  // solo gotas que empezaron con el desgarro abierto (y, cerrado ya, las que cayeron antes de cerrarse)
  float tOpen=uOpenT>0.?t-uOpenT:(uClkPrev>0.?t-uClkBack-uClkPrev:1e9),tClose=uOpenT>0.?1e9:t-uClkBack;
  float ds=t-tau;
  if(ds<tOpen||ds>tClose)return;
  float tauEnd=P-wait;
  float tg=.45+.8*hash(hn+1.3);
  if(tau<tg){                                                // 1) se hincha colgando de la tira
    float k=tau/tg,rr=r*mix(.3,1.,k*k);
    vec2 c=s0+vec2(0.,rr*1.1+.006*k);
    blob(qs,c,vec2(rr,rr*(1.+.25*k)),I,col);                   // pegada a la tira: late con ella
    if(abs(qs.x-s0.x)<rr*.35&&qs.y>s0.y-.003&&qs.y<c.y){I=max(I,.8);col=BL;}
    return;
  }
  float tf=tau-tg;
  bool hit=gBox&&abs(s0.x)<bX&&s0.y<bT-r;
  float th=hit?sqrt(2.*max(bT-r*1.5-s0.y,0.)/g):1e9;
  if(!hit){                                                   // 2) cae hasta el suelo y hace charco
    float y0=s0.y+r*1.1,thF=sqrt(2.*max(qF-r-y0,0.)/g);
    if(tf<thF)falling(q,s0+vec2(0.,r*1.1+.5*g*tf*tf),g*tf,r,I,col);
    else if(fm)splat(q,s0.x,qF,tf-thF,tauEnd-tg-thF,r,hn,1.,uCell/px,I2,C2);
    return;
  }
  if(tf<th){falling(q,s0+vec2(0.,r*1.1+.5*g*tf*tf),g*tf,r,I,col);return;}  // 2) cae sobre la caja
  float ts=tf-th,dir=s0.x>=0.?1.:-1.;
  vec2 imp=vec2(s0.x,bT);
  if(ts<.4)for(int i=0;i<4;i++){                             // 3) salpicadura
    float a=(float(i)-1.5)*.6+(hash(hn+float(i)*.37)-.5)*.4;
    vec2 v=vec2(sin(a),-cos(a))*(.3+.25*hash(hn+float(i)+.5));
    vec2 pp=imp+v*ts+vec2(0.,.5*g*ts*ts-.006);
    if(pp.y<bT-.002)blob(q,pp,vec2(.0065),I,col);
  }
  float acc=.1+.22*hash(hn+2.7);                              // la sangre se pega: arranca despacio
  float tsl=sqrt(2.*max(bX-abs(s0.x),0.)/acc);
  float H=-2.*bT,acc2=.12+.18*hash(hn+3.1),tsd=sqrt(2.*H/acc2);
  float hang=.3+.6*hash(hn+3.3);
  float sx=dir*(bX+r*.7);                                  // por fuera del lateral
  float xe=s0.x,ye=bT;
  if(ts<tsl){                                                 // 4) resbala por encima, temblando
    xe=s0.x+dir*.5*acc*ts*ts;
    float wob=sin(ts*24.)*exp(-ts*4.),sq=mix(2.,1.4,smoothstep(0.,.15,ts))+.3*wob;
    blob(q,vec2(xe,bT-r/sq),vec2(r*sq,r/sq),I,col);
  } else if(ts<tsl+tsd){                                      // 5) baja por el lateral
    xe=dir*bX;
    float tt=ts-tsl;ye=bT+.5*acc2*tt*tt;
    blob(q,vec2(sx,ye),vec2(r*.8,r*1.25),I,col);
  } else if(ts<tsl+tsd+hang){                                 // 6) cuelga de la esquina y engorda
    xe=dir*bX;ye=-bT;
    float k=(ts-tsl-tsd)/hang;
    vec2 c=vec2(sx,-bT+r*(.4+1.3*k));
    blob(q,c,vec2(r*(1.-.15*k),r*(1.+.55*k)),I,col);
    if(abs(q.x-sx)<r*.4&&q.y>-bT&&q.y<c.y){I=max(I,.8);col=BL;}
  } else {                                                    // 7) se suelta y cae
    xe=dir*bX;ye=-bT;
    float tt=ts-tsl-tsd-hang,y0=-bT+r*1.9,thF=sqrt(2.*max(qF-r-y0,0.)/g);
    if(tt<thF)falling(q,vec2(sx,y0+.5*g*tt*tt),g*tt,r,I,col);
    else if(fm)splat(q,sx,qF,tt-thF,tauEnd-tg-th-tsl-tsd-hang-thF,r,hn,1.,uCell/px,I2,C2); // y hace charco abajo
  }
  // rastro: fila de celdas encima de la caja y columna del lateral; se seca con el tiempo
  float fade=1.-smoothstep(2.5,P*.8,ts);
  if(fade>.05){
    float x=gCI.x*uCell.x/px;
    bool top=gCI.y==-3.&&x>min(s0.x,xe)&&x<max(s0.x,xe);
    bool side=ts>tsl&&gCI.x==dir*(gNW+1.)&&gCI.y>=-2.&&gCI.y*uCell.y/px<ye;
    if(top||side){
      float thin=top?mix(.65,.35,abs(x-s0.x)/max(abs(xe-s0.x),1e-3)):.45; // más fino al final
      if(hash(gCI+n)>.82)thin+=.25;                                     // gotitas que se quedan
      I=max(I,thin*fade+.08);col=BL;
    }
  }
}
void drop(vec2 q,vec2 p0,float seed,float t,inout float I,inout vec3 col){
  float dI=0.;vec3 dC=vec3(0.);
  dropCore(q,p0,seed,t,false,I,col,dI,dC);
}
// colgajo que cuelga de E con largo L, balanceándose
bool flap(vec2 q,vec2 E,float L,float w,float lean,float ph0,float t,inout float I,inout vec3 col){
  float u=(q.y-E.y)/L;
  if(u<0.||u>1.)return false;
  float xc=E.x+lean*u+sin(t*1.9+ph0)*.018*u*u;
  float wd=w*(1.-.85*u*u)*(.85+.3*noise(vec2(q.y*50.,ph0)));
  float d=(q.x-xc)/max(wd,1e-4);
  if(abs(d)>1.)return false;
  flesh(q,d*.8,q.y,t,I,col);
  if(u>.78){I=max(I,.85);col=mix(col,vec3(.5,0.,.02),smoothstep(.78,.95,u));} // punta empapada
  return true;
}

// ---- reloj: cifras altas y redondeadas (campo emborronado cortado por la mitad) con relieve,
// sangre que baja por dentro y gotas que se forman en los puntos más bajos de cada cifra y caen.
float clkField(vec2 p,float lod){
  float v=0.;
  for(int i=0;i<5;i++){
    vec2 uv=vec2(p.x-uClkC[i].x+uClkS.x*.5,p.y+uClkS.z)/uClkS.xy;
    if(uClkC[i].y<0.||uv.x<0.||uv.x>1.||uv.y<0.||uv.y>1.)continue;
    v=max(v,textureLod(uClk,vec2((uClkC[i].y+uv.x)*uClkW.y,uv.y),lod).r);
  }
  return v;
}
void cdrop(vec2 q,vec2 s,float seed,float t,inout float I,inout vec3 col){
  float H=uClkH;
  float P0=6.+6.*hash(vec2(seed,4.1)),P=P0+sqrt(2.*max(uClkF-s.y,0.)/(uR*1.3))+2.5; // tiempo para caer y encharcar
  float off=hash(vec2(seed,5.3));
  float n=floor(t/P+off),tau=fract(t/P+off)*P;
  vec2 hn=vec2(seed*2.3+.7,n);
  if(hash(hn+.31)<.35)return;                                 // este ciclo no gotea
  float r=max(H*(.05+.03*hash(hn+.52)),uCell.x*2.);
  if(abs(q.x-s.x)>(q.y>uClkF-uR*.35?uR*.45:r*2.5)||q.y<s.y-r)return; // en el suelo la salpicadura se abre
  float wait=hash(hn+.94)*P0*.35;tau-=wait;if(tau<0.)return;
  float ds=t-tau;
  if(ds<max(0.,t-uClkBack+1.2))return;                        // solo gotas nacidas con el reloj ya entero
  float tm0=uOpenT>0.?t-uOpenT:1e9;                           // cuándo empezó a derretirse el reloj
  if(ds>tm0)return;                                           // derretido: ya no nacen gotas
  float tg=min(1.2+1.8*hash(hn+1.3),tm0-ds);                  // y la que colgaba se suelta
  vec2 s0=s-vec2(0.,r*.15);
  if(tau<tg){                                                 // se hincha colgando de la cifra
    float k=tau/tg,rr=r*mix(.45,1.,k*k);
    vec2 c=s0+vec2(0.,rr*.9+.3*r*k*k);
    blob(q,c,vec2(rr*(1.-.1*k),rr*(1.+.35*k)),I,col);
    if(abs(q.x-s0.x)<rr*.45&&q.y<c.y){I=max(I,.85);col=BL;}  // cuello
    return;
  }
  float tf=tau-tg,g=uR*1.3;
  if(tf<.35){float rr=r*.45*(1.-tf/.35);blob(q,s0+vec2(0.,rr),vec2(rr*.9,rr*1.1),I,col);} // el resto se recoge
  float y0=s0.y+r*1.8,th=sqrt(2.*max(uClkF-r-y0,0.)/g);       // cuándo llega al suelo
  if(tf<th){                                                  // cae acelerando y se estira
    vec2 c=vec2(s0.x,y0+.5*g*tf*tf);
    float v=g*tf/uR,el=1.+min(v*.55,.7);
    blob(q,c,vec2(r/sqrt(el),r*el),I,col);
    float tl=min(v*.05,.05)*uR;
    if(abs(q.x-c.x)<r*.3&&q.y<c.y&&q.y>c.y-r*el-tl){I=max(I,.7);col=BL;}
    return;
  }
  splat(q,s0.x,uClkF,tf-th,P-wait-tg-th,r,hn,uR,uCell,I,col); // en el suelo
}
void clockAt(vec2 gp,float t,float beat,float ring,inout float I,inout vec3 col){
  vec2 p=gp-uClkO;
  vec2 wd=normalize(gp-uHeart+1e-3);
  float H=uClkH;
  if(p.x<-H*.4-uR*.45||p.x>uClkW.x+H*.4+uR*.45||p.y<-H*.4)return;
  // Al abrirse el corazón (modo contraseña) el reloj se derrite: cada columna se convierte en sangre,
  // resbala despacio (espesa) y cae con gravedad estirándose en chorros que se rompen en gotas; abajo
  // queda un charco que se seca. Al cerrarse vuelve llenándose de sangre de abajo arriba.
  float mt=uOpenT>0.?uOpenT:0.;
  float colx=floor(p.x/uCell.x);
  float tm=max(mt-(.08+.45*hash(vec2(colx,3.7))+.25*hash(vec2(floor(colx/3.),8.1))),0.);
  float fall=0.,str=1.;
  if(mt>0.){
    float g=uR*1.3,tv=max(tm-.35,0.);
    fall=H*.12*min(tm,.35)/.35+.5*g*tv*tv;                    // primero resbala, luego cae
    str=1.+2.5*tm*tm;                                         // y se estira
  }
  if(p.y<(mt>0.?uClkF:H*1.3)){
    float lod=max(log2(uCell.y*200./H)-1.,0.);
    p-=wd*ring*H*.035;                                        // la onda que pasa abomba las cifras
    vec2 pm=vec2(p.x,(p.y-fall)/str);
    float v=clkField(pm,lod);
    if(mt>0.)v*=1.-step(uClkF,p.y);
    I*=1.-.85*smoothstep(.02,.35,v)*(1.-smoothstep(.2,.9,tm));// fondo oscuro alrededor: contraste
    float th=min(tm,1.2)*.18;
    float a=smoothstep(.36+th,.64+th,v);                      // los chorros adelgazan
    if(tm>.3)a*=step(.38,noise(vec2(colx*.7,(p.y-fall)*.035-tm*1.5))); // se rompen en gotas
    if(mt==0.&&uClkBack<1.4)a*=step((1.-uClkBack/1.2)*H*1.1,p.y+H*.05*noise(vec2(colx*.5,t*3.))); // vuelve llenándose
    if(a>0.){
      vec2 gr=vec2(clkField(p+vec2(uCell.x,0.),lod)-clkField(p-vec2(uCell.x,0.),lod),
                   clkField(p+vec2(0.,uCell.y),lod)-clkField(p-vec2(0.,uCell.y),lod));
      vec3 n=normalize(vec3(-gr*2.2,1.)),L=normalize(vec3(-.5,-.6,.65));
      float dif=max(dot(n,L),0.),spec=pow(max(dot(reflect(-L,n),vec3(0,0,1)),0.),12.);
      float fl=fbm(vec2(p.x*.035,p.y*.012-t*.35));
      float pul=smoothstep(.3,1.,sin(p.y*.05-t*3.+fl*4.));     // sangre bajando por dentro
      float Ic=(.42+.45*dif+.35*spec+.12*pul)*(.92+.1*beat)+.45*ring;
      vec3 cc=mix(vec3(.4,0.,.03),vec3(1.,.07,.08),clamp(dif*1.1,0.,1.));
      cc=mix(cc,vec3(1.,.5,.4),spec*.7);
      cc=mix(cc,BL,pul*.35);
      cc=mix(cc,vec3(1.,.38,.22),clamp(ring,0.,1.)*.55);       // y la ilumina
      float bl=smoothstep(0.,.5,tm);                          // se vuelve sangre
      cc=mix(cc,BL,bl);Ic=mix(Ic,.95,bl);
      I=mix(I,Ic,a);col=mix(col,cc,a);
    }
  }
  float mm=mt>0.?mt:(uClkPrev>0.?uClkPrev+uClkBack:0.);      // tiempo desde que empezó a derretirse
  if(mm>0.){                                                  // charco abajo, a lo ancho del reloj
    float g=uR*1.3,land=sqrt(2.*max(uClkF-H,0.)/g)+.6;
    float k=smoothstep(land,land+.8,mm),dry=1.-smoothstep(6.,14.,mm);
    float ph=uCell.y*(1.2+1.3*noise(vec2(p.x*.012,7.)))*k;
    if(p.x>-H*.1&&p.x<uClkW.x+H*.1&&p.y>uClkF-ph&&p.y<uClkF&&dry>.05){I=max(I,.9*dry+.05);col=mix(BL,vec3(.3,0.,.02),1.-dry);}
  }
  if(uClkBack<1.4)return;
  for(int k=0;k<15;k++)if(uDrip[k].z>.5)cdrop(p,uDrip[k].xy,float(k),t,I,col);
}

// Charcos de las gotas de las tiras, aparte de las tiras: así siguen secándose aunque el corazón se
// cierre. Geometría del desgarro abierto del todo (que es cuando caen); mismas gotas que drop().
void floorPools(vec2 q,float t,float bsc,inout float I,inout vec3 col){
  float qF=(uFloor-uHeart.y)/(uR*bsc);
  if(q.y<qF-.35)return;
  float sG=gSep,aG=gAng,bX=gBoxX,bT=gBoxTop,bN=gNW,bP=gPx,bS=gBsc;vec2 pG=gPiv;bool bB=gBox;
  gBsc=bsc;gSep=.66;gAng=.2;gPiv=vec2(0.,1.15);gPx=uR*bsc;gBox=true;
  gNW=floor(min(uR*.46,.66*uR*.92)/uCell.x);gBoxX=(gNW+.5)*uCell.x/gPx;gBoxTop=-2.5*uCell.y/gPx;
  float dI=0.;vec3 dC=vec3(0.);
  for(int k=0;k<9;k++){
    float h1=hash(vec2(k,21.)),h2=hash(vec2(k,23.)),h3=hash(vec2(k,29.));
    if(h3>=.45)continue;                                      // solo las tiras enteras gotean
    float y0=-.6+float(k)*.15+h1*.06;
    if(imgAt(vec2(crack(y0),y0),3.)<.15)continue;
    float y1=y0+(h2-.5)*.1;
    vec2 A=fwdL(vec2(crack(y0)-.004,y0)),B=fwdR(vec2(crack(y1)+.004,y1));
    float th=(.04+.03*h1)*.42;
    dropCore(q,vec2(mix(A.x,B.x,.5),mix(A.y,B.y,.5)+.255+th*.6),float(k)+h2,t,true,dI,dC,I,col);
  }
  for(int k=0;k<(uHasImg>.5?2:0);k++){
    float y0=k==0?-.74:-.5,dy=k==0?.24:-.2,th=(k==0?.05:.042)*.42,sag=.215;
    vec2 A=fwdL(vec2(crack(y0)-.004,y0)),B=fwdR(vec2(crack(y0+dy)+.004,y0+dy));
    float sl=clamp(.5+(B.y-A.y)/(8.*sag),.1,.9);
    dropCore(q,vec2(mix(A.x,B.x,sl),mix(A.y,B.y,sl)+sag*4.*sl*(1.-sl)+th*.6),20.+float(k),t,true,dI,dC,I,col);
  }
  gSep=sG;gAng=aG;gPiv=pG;gBox=bB;gBoxX=bX;gBoxTop=bT;gNW=bN;gPx=bP;gBsc=bS;
}

void main(){
  vec2 cell=floor(gl_FragCoord.xy);
  vec2 gp=uOrigin+(cell+.5)*uCell-uShift;
  float t=uT,ph=fract(t/uPeriod);
  float lub=exp(-pow((ph-.05)/.045,2.)),dub=exp(-pow((ph-.30)/.04,2.)),beat=lub+.6*dub;
  // Ondas: en cada latido la sangre sale disparada del centro del corazón (rápida por dentro) y, al
  // llegar al borde, sigue como onda por todas las pantallas. Coordenadas globales: van sincronizadas.
  float Dc=length(gp-uHeart);
  float D=Dc+(fbm(gp*.0025+vec2(t*.05,0.))-.5)*70.;
  float r0=uR*1.05, a0=.22*uPeriod;
  float ring=0.,blood=0.;
  for(int k=0;k<14;k++){
    float age=(ph-.05)*uPeriod+float(k)*uPeriod;if(age<0.)continue;
    float r=age<a0?r0*age/a0:r0+(age-a0)*uSpeed;
    float x=D-r,w=16.+age*6.,a=1.6/(1.+age*.45);
    ring+=a*(exp(-x*x/(w*w))+.35*exp(-pow((x+2.4*w)/(.9*w),2.)));
    blood+=exp(-pow((Dc-r)/(uR*.12),2.))*step(age,a0*1.3);
    float a2=age-.25*uPeriod;if(a2>0.){float r2=a2<a0?r0*a2/a0:r0+(a2-a0)*uSpeed;float x2=D-r2,w2=14.+a2*6.;ring+=.55*a*exp(-x2*x2/(w2*w2));}
  }
  // fondo: humo rojo que fluye y se deforma al pasar las ondas
  vec2 dir=(gp-uHeart)/max(Dc,1.);
  float n=fbm(gp*.004+vec2(t*.035,-t*.022)-dir*ring*.35);
  float n2=noise(gp*.02+vec2(0.,t*.6));
  float bg=.13*smoothstep(.5,.95,n)+.05*n2*smoothstep(.45,.8,n);
  if(uHeartOn>.5)bg*=mix(.2,1.,smoothstep(.8*uR,1.5*uR,Dc));
  float I=bg+.6*ring;
  vec3 col=mix(vec3(.35,0.,.04),vec3(1.,.06,.08),smoothstep(.1,.7,I));
  col=mix(col,vec3(1.,.38,.22),smoothstep(.75,1.3,ring)*.6);
  if(uClock>.5)clockAt(gp,t,beat,ring,I,col); // detrás del corazón
  if(uHeartOn>.5&&uLock>.5&&uHasImg>.5){       // charcos de las tiras en el suelo
    float b0=1.+.045*lub+.025*dub;
    floorPools((gp-uHeart)/uR/b0,t,b0,I,col);
  }
  if(uHeartOn>.5&&(uHasImg>.5||uLock>.5)){ // sin imagen: solo el campo de contraseña
    vec2 q=(gp-uHeart)/uR;
    q/=1.+.045*lub+.025*dub;
    // Desgarro: primero el tejido se estira (rendija pequeña, fibras tensas) y luego se rompe y
    // las dos mitades se abren girando hacia fuera sobre un punto de debajo del corazón.
    float op=uOpen;
    float sep=.66*mix(.04*smoothstep(0.,.3,op),1.,smoothstep(.27,1.,op));
    float ang=.2*smoothstep(.27,1.,op);
    vec2 piv=vec2(0.,1.15);
    gSep=sep;gAng=ang;gPiv=piv;
    // geometría del campo de contraseña en unidades de q (para que las gotas choquen con él)
    float bsc=1.+.045*lub+.025*dub;
    gPx=uR*bsc;gBsc=bsc;
    gCI=floor((gp-uHeart)/uCell+.5);
    gBox=uLock>.5&&smoothstep(.55,.85,op)>.5;
    gNW=floor(min(uR*.46,sep*uR*.92)/uCell.x);
    gBoxX=(gNW+.5)*uCell.x/gPx;
    gBoxTop=-2.5*uCell.y/gPx;
    vec2 ql=rot(-ang)*(q+vec2(sep,0.)-piv)+piv;
    vec2 qr=rot(ang)*(q-vec2(sep,0.)-piv)+piv;
    bool onL=ql.x<crack(ql.y),onR=qr.x>crack(qr.y);
    // sombra proyectada abajo a la derecha (da sensación de que flota sobre el fondo)
    vec2 so=vec2(.08,.1);
    float sh=0.;
    if((ql-so).x<crack((ql-so).y))sh=max(sh,imgAt(ql-so,5.));
    if((qr-so).x>crack((qr-so).y))sh=max(sh,imgAt(qr-so,5.));
    I*=1.-clamp(sh*1.8,0.,.9);
    vec3 hc;float Ih=-1.,edge=1.;vec2 qq=q;
    if(onL){Ih=heartAt(ql,t,ph,beat,blood,hc);edge=crack(ql.y)-ql.x;qq=ql;}
    else if(onR){Ih=heartAt(qr,t,ph,beat,blood,hc);edge=qr.x-crack(qr.y);qq=qr;}
    if(Ih>=0.){
      if(op>0.&&edge<.035){
        // borde roto: tejido en carne viva, fibroso, con sangre
        float f=noise(qq*vec2(25.,140.)+3.),w=smoothstep(.035,0.,edge)*smoothstep(0.,.12,op);
        Ih=mix(Ih,.35+.6*f,w);
        hc=mix(hc,mix(vec3(.4,0.,.04),vec3(1.,.22,.16),f),w);
        if(edge<.01){Ih=mix(Ih,.95,w);hc=mix(hc,mix(vec3(.55,0.,.03),vec3(1.,.4,.32),step(.7,f)),w);} // filo mojado
      }
      I=Ih*(1.-.12*op);col=hc;
    } else {
      float g=onL?imgAt(ql,5.5):(onR?imgAt(qr,5.5):0.);
      float h=g*(.3+.5*beat);
      I+=h;col=mix(col,vec3(.85,.02,.07),clamp(h*2.,0.,1.));
    }
    if(op>0.){
      // pliegues de carne entre las dos mitades: tiras que se estiran y se descuelgan por su peso;
      // unas aguantan (balanceándose) y otras se parten y quedan colgando de cada borde, goteando
      for(int k=0;k<9;k++){
        float h1=hash(vec2(k,21.)),h2=hash(vec2(k,23.)),h3=hash(vec2(k,29.));
        float y0=-.6+float(k)*.15+h1*.06;
        if(imgAt(vec2(crack(y0),y0),3.)<.15)continue;
        float y1=y0+(h2-.5)*.1;
        vec2 A=fwdL(vec2(crack(y0)-.004,y0)),B=fwdR(vec2(crack(y1)+.004,y1));
        float snap=h3<.45?9.:.32+.4*h2;
        float w0=.04+.03*h1;
        if(op<snap){
          float s=(q.x-A.x)/max(B.x-A.x,1e-3);
          if(s<0.||s>1.)continue;
          float st=clamp(op/min(snap,1.),0.,1.),mid=1.-abs(2.*s-1.);
          float sag=(.015+.24*smoothstep(.2,1.,op))*(snap>2.?1.:1.-.4*st)+.014*sin(t*1.3+float(k)*2.1)*smoothstep(.3,1.,op);
          float yc=mix(A.y,B.y,s)+sag*4.*s*(1.-s);
          float th=w0*mix(1.,snap>2.?.42:.12+.3*(1.-st),mid);
          float d=(q.y-yc)/th;
          if(abs(d)<1.)flesh(q,d,s,t,I,col);
          // gota que cuelga del punto más bajo de las tiras enteras
          if(snap>2.){
            drop(q,vec2(mix(A.x,B.x,.5),mix(A.y,B.y,.5)+sag+th*.6),float(k)+h2,t,I,col);
          }
        } else {
          float L=min(.08+.9*(op-snap),.26+.22*h1);
          flap(q,A,L,w0,.035,float(k)*3.,t,I,col);
          flap(q,B,L*(.8+.4*h2),w0,-.035,float(k)*3.+1.,t,I,col);
        }
      }
      // lenguas de tejido sueltas colgando de los bordes rotos
      for(int k=0;k<8;k++){
        float h1=hash(vec2(k,41.)),h2=hash(vec2(k,43.));
        float y=-.5+h1*1.05;
        if(op<.35||imgAt(vec2(crack(y),y),3.)<.2)continue;
        bool left=k<4;
        vec2 E=left?fwdL(vec2(crack(y)-.002,y)):fwdR(vec2(crack(y)+.002,y));
        float L=(.1+.22*h2)*smoothstep(.35,.8,op);
        flap(q,E,L,.022+.018*h2,left?.03:-.03,float(k)*1.7+5.,t,I,col);
      }
      // dos tiras más arriba y en diagonal (un extremo más alto que el otro); no se rompen
      for(int k=0;k<(uHasImg>.5?2:0);k++){
        float y0=k==0?-.74:-.5, dy=k==0?.24:-.2;
        float w0=k==0?.05:.042;
        vec2 A=fwdL(vec2(crack(y0)-.004,y0)),B=fwdR(vec2(crack(y0+dy)+.004,y0+dy));
        float s=(q.x-A.x)/max(B.x-A.x,1e-3);
        if(s<0.||s>1.)continue;
        float mid=1.-abs(2.*s-1.);
        float sag=(.015+.2*smoothstep(.2,1.,op))+.014*sin(t*1.2+float(k)*2.7)*smoothstep(.3,1.,op);
        float yc=mix(A.y,B.y,s)+sag*4.*s*(1.-s);
        float th=w0*mix(1.,.42,mid);
        float d=(q.y-yc)/th;
        if(abs(d)<1.)flesh(q,d,s,t,I,col);
        // gota desde el punto más bajo de la tira
        float sl=clamp(.5+(B.y-A.y)/(8.*max(sag,.01)),.1,.9);
        drop(q,vec2(mix(A.x,B.x,sl),mix(A.y,B.y,sl)+sag*4.*sl*(1.-sl)+th*.6),20.+float(k),t,I,col);
      }
    }
    // campo de contraseña: rectángulo ASCII rojo; cada carácter escrito es un símbolo que cambia sin parar
    if(uLock>.5){
      float ba=smoothstep(.55,.85,op);
      if(ba>0.){
        vec2 rel=gp-uHeart;
        rel.x+=sin(uWrong*55.)*exp(-uWrong*5.)*uCell.x*2.5; // sacudida si la contraseña falla
        vec2 c=floor(rel/uCell+.5);
        float nW=floor(min(uR*.46,sep*uR*.92)/uCell.x);
        float nc=min(uLen,nW-2.);
        float bx=abs(c.x),by=abs(c.y);
        float flash=exp(-uWrong*3.);
        if((by==2.&&bx<=nW)||(bx==nW&&by<=2.)){
          I=mix(I,.9+.1*sin(t*4.+c.x*.4),ba);
          col=mix(col,mix(vec3(1.,.06,.07),vec3(1.,.5,.2),flash),ba);
        } else if(by<2.&&bx<nW){
          I*=1.-ba;
          float k=c.x+(nc-1.);
          if(c.y==0.&&nc>0.&&k>=0.&&k<=2.*(nc-1.)&&mod(k,2.)==0.){
            float r=hash(vec2(c.x,floor(t*28.)+c.x*3.1));
            I=mix(I,.35+.65*r,ba);col=vec3(1.,.1+.25*r,.08);
          } else if(c.y==0.&&c.x==(nc>0.?nc+1.:0.)&&fract(t*1.6)<.5){
            I=mix(I,.45,ba);col=vec3(1.,.1,.08); // cursor
          }
        }
      }
    }
  }
  I=clamp(I,0.,1.);
  o=vec4(min(col*(.55+.65*I),vec3(1.)),I);
}
