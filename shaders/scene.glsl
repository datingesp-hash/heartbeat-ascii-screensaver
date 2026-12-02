#version 300 es
precision highp float;
uniform float uT,uPeriod,uSpeed,uHeartOn,uR,uTilt,uHasImg;
uniform float uOpen,uOpenT,uLen,uWrong,uLock; // desgarro (0..1), segundos desde que empezó, caracteres, segundos desde el fallo, modo contraseña
uniform vec2 uOrigin,uCell,uShift,uHeart;
uniform sampler2D uImg;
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
float crack(float y){return .045*(fbm(vec2(y*4.,7.3))-.5)*2.+.018*sin(y*31.)+.008*sin(y*83.+1.);}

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
  if(uHeartOn>.5&&uHasImg>.5){
    vec2 q=(gp-uHeart)/uR;
    q/=1.+.045*lub+.025*dub;
    // Desgarro: primero el tejido se estira (rendija pequeña, fibras tensas) y luego se rompe y
    // las dos mitades se abren girando hacia fuera sobre un punto de debajo del corazón.
    float op=uOpen;
    float sep=.66*mix(.04*smoothstep(0.,.3,op),1.,smoothstep(.27,1.,op));
    float ang=.2*smoothstep(.27,1.,op);
    vec2 piv=vec2(0.,1.15);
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
        if(edge<.008){Ih=mix(Ih,.95,w);hc=mix(hc,vec3(.55,0.,.03),w);}
      }
      I=Ih*(1.-.12*op);col=hc;
    } else {
      float g=onL?imgAt(ql,5.5):(onR?imgAt(qr,5.5):0.);
      float h=g*(.3+.5*beat);
      I+=h;col=mix(col,vec3(.85,.02,.07),clamp(h*2.,0.,1.));
    }
    if(op>0.){
      // fibras que unen las dos mitades: se tensan, se estiran y se rompen una a una
      for(int k=0;k<10;k++){
        float yk=-.62+float(k)*.15+hash(vec2(k,3.))*.07;
        float snap=.16+.26*hash(vec2(k,7.));
        if(op>=snap||abs(q.x)>sep+.03)continue;
        if(imgAt(vec2(crack(yk),yk),3.)<.15)continue;
        float xn=q.x/(sep+.03),u=op/snap;
        float d=abs(q.y-yk-.07*u*(1.-xn*xn));
        float th=.011*(1.-u)+.003;
        if(d<th){I=.6+.35*noise(q*vec2(300.,40.));col=vec3(.55,0.,.05);}
      }
      // gotas de sangre que caen de los bordes rotos
      for(int k=0;k<12;k++){
        float h1=hash(vec2(k,11.)),h2=hash(vec2(k,13.)),h3=hash(vec2(k,17.));
        float st=.3+h3*1.6,per=1.6+h2*1.4;
        if(uOpenT<st)continue;
        float age=mod(uOpenT-st,per);
        float y0=-.45+h2*.75;
        float x0=(h1<.5?-1.:1.)*(sep*.97-.015-.03*h3)+crack(y0);
        vec2 pos=vec2(x0,y0+.55*age*age);
        float r=.014+.008*h1;
        if(length((q-pos)*vec2(1.,.55))<r){I=.95;col=vec3(.5,0.,.02);}
        else if(abs(q.x-pos.x)<.005&&q.y<pos.y&&q.y>pos.y-.1*min(age,1.)){I=max(I,.55);col=vec3(.42,0.,.03);}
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
