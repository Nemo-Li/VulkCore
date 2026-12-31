// Run from tools/vfx-studio with node_modules/.bin/tsx scripts/sword-wave.ts
import { writeFile } from 'node:fs/promises';
import { makeDocument, makeLayer, parseDocument, type LayerKind } from '../src/core/model';
import { exportNativeEffect } from '../src/editor/native-effect';

const doc = makeDocument('裂空斩');
doc.id = 'sword-wave';
doc.duration = 1.08;
doc.seed = 472;
doc.loop = false;
const launch = 0.22;
const flight = doc.duration - launch;
function add(kind: LayerKind, id: string, start: number, duration: number) {
  const l = makeLayer(kind, { id, name: id, start, duration });
  l.transform.position = [0, 0, 0];
  l.material.softness = 0;
  doc.layers.push(l);
  return l;
}

// Reuse the cylinder's 40 longitudinal segments as a pair of curved rails.
// The leading rail matches SwordSweep in Gameplay/SwordWave.hpp (local +Z).
doc.shaders = [
  {
    id: 'edge',
    name: 'Crescent',
    profile: 'mesh',
    uniforms: [{ name: 'uBand', type: 'float', default: 0 }],
    vertex: /* glsl */ `
precision highp float;
uniform float uTime, uProgress, uBand;
out vec2 vUv;
void main(){
    float x=uv.x*2.-1., h=uv.y, k=1.-x*x;
    vec3 p=vec3(4.6*x,0.575*x,-2.65*x*x);
    float speed=uTime*24.;
    if(uBand<0.){
        float f=smoothstep(0.,1.,uProgress);
        float a=x*1.62+2.4*(1.-f);
        float r=2.65-h*1.25*k;
        p=vec3(sin(a)*r,0.5*sin(a)-h*0.26,cos(a)*r-2.05);
    }else if(uBand<0.5){
        p+=vec3(0.,-0.20,-1.95)*(h-.14)*k;
    }else if(uBand<1.5){
        p+=vec3(0.,0.94,0.18)*(h-.5)*k;
    }else{
        float signY=uBand<2.5?1.:-1.;
        float flutter=sin(x*9.+speed)*0.05;
        p+=vec3(0.,signY*(.23+h*.095+flutter),-.51-h*.7+flutter)*k;
        p.z-=.24+.23*sin(x*5.+speed*.6)+.85*x*x;
    }
    vUv=uv;
    gl_Position=projectionMatrix*modelViewMatrix*vec4(p,1.);
}`,
    fragment: /* glsl */ `
precision highp float;
in vec2 vUv;
uniform float uBand, uProgress, uTime;
out vec4 outColor;
void main(){
    float x=vUv.x, y=vUv.y;
    float k=sin(x*3.14159265);
    float d=abs(y-(uBand<.5?.14:.5));
    float ripples=sin(x*41.+uTime*37.)*.04+sin(x*83.-uTime*27.)*.023;
    float width=max(.07,pow(max(k,0.),.48));
    float edge=1.-smoothstep(.012,.075+fwidth(y),d/width);
    float veil=exp(-5.5*d/width);
    float wisp=exp(-48.*abs(y-.51-ripples))*.28;
    vec3 c=vec3(.015,.52,1.3)*(veil*1.65+wisp)+vec3(.54,2.1,2.8)*veil*veil;
    c+=vec3(6.,6.,5.9)*edge;
    float fade=(1.-smoothstep(.75,1.,uProgress))*smoothstep(0.,.065,k);
    if(uBand<0.) fade*=smoothstep(.0,.4,uProgress);
    if(uBand>1.5){
        float stroke=smoothstep(-.48,.84,sin(19.*x+uTime*30.+uBand*4.));
        c=(uBand<2.5?vec3(.08,2.6,4.):vec3(3.,1.2,.23))*(veil+.52*edge)*stroke;
    }
    outColor=vec4(c,fade);
}`,
  },
  {
    id: 'rupture',
    name: 'Fracture and pressure front',
    profile: 'post',
    vertex: '',
    uniforms: [],
    fragment: /* glsl */ `
precision highp float;
in vec2 vUv;
uniform sampler2D tDiffuse, uSceneDepth;
uniform vec2 uResolution;
uniform float uTime, uWorldScale;
uniform vec3 uPostCenter;
out vec4 outColor;
float hash(float n){ return fract(sin(n*27.17+1.7)*4173.37); }
float jag(float y){
    float f=floor(y);
    return mix(hash(f),hash(f+1.),fract(y))-.5;
}
float luma(vec2 p){return dot(texture(tDiffuse,p).rgb,vec3(.27,.62,.11));}
void main(){
    float t=uTime-.22;
    vec2 aspect=vec2(uResolution.x/uResolution.y,1.);
    vec4 clip=projectionMatrix*vec4(uPostCenter,1.);
    vec2 center=clip.w>0.?clamp(.5+.5*clip.xy/clip.w,vec2(.07),vec2(.93)):vec2(.5);
    vec2 v=(vUv-center)*aspect;
    float r=length(v);
    vec2 n=v/max(.0001,r);
    float beat=floor(max(t,0.)*30.);
    float windup=smoothstep(-.21,-.03,t)*(1.-smoothstep(-.01,.045,t));
    float power=smoothstep(-.018,.018,t)*(1.-smoothstep(.31,.83,t));
    float snap=exp(-abs(t-.045)*13.);
    float ring=abs(r-(.035+max(t,0.)*2.65));
    float pressure=exp(-ring*44.)*power;
    float angle=atan(v.y,v.x+.000001);
    float spokes=pow(hash(floor(146.*angle)+beat*431.),15.)*smoothstep(.21,.84,r);
    // Coarse fracture, finer chips and drifting branches in the distant sky.
    float h=v.y;
    float axis=v.x-.54*h-.21*jag(11.*h)-.052*jag(34.*h)-.016*jag(93.*h);
    float fork=h-.085-.48*abs(v.x+.09)-.081*jag(11.*v.x)-.03*jag(42.*v.x)-.01*jag(119.*v.x);
    float branch=abs(fork)+.015*(1.-smoothstep(.13,.17,h));
    float line=min(abs(axis),1.7*branch);
    float open=power*smoothstep(.0,.17,h)*(1.-smoothstep(.04+max(t,0.)*3.5,.26+max(t,0.)*3.5,r));
    float lip=.028*open*(.73+.63*jag(18.*h));
    float seam=abs(line-lip);
    float tilt=dot(v,vec2(.125,1.));
    vec2 duv=(n*(pressure*.024+snap*.007*exp(-r*2.)-windup*.008)
        +vec2(sign(axis)*open*.011,sign(tilt)*snap*.009))/aspect;
    vec2 at=clamp(vUv-duv,vec2(.002),vec2(.998));
    float depth=texture(uSceneDepth,at).r;
    vec3 color=texture(tDiffuse,at).rgb;
    vec2 fringe=n*(.003*snap+.005*pressure)/aspect;
    color.r=texture(tDiffuse,at+fringe).r;
    color.b=texture(tDiffuse,at-fringe).b;
    color*=1.-(.44*windup+.43*power)*smoothstep(.11,.73,r);
    vec3 ice=vec3(.12,.91,1.72);
    vec3 fire=vec3(2.5,.87,.17);
    if(t>=0. && t<.093){
        vec2 px=1.6/uResolution;
        float outline=abs(luma(at+vec2(px.x,0))-luma(at-vec2(px.x,0)))+
                      abs(luma(at+vec2(0,px.y))-luma(at-vec2(0,px.y)));
        float value=smoothstep(.17,.51,dot(color,vec3(.22,.68,.1)));
        vec3 ink=vec3(.008,.018,.051), paper=vec3(1.12,1.19,1.12);
        vec3 printColor=beat<1.?mix(ink,paper,value):mix(ink,ice*.22,value);
        printColor+=smoothstep(.055,.34,outline)*mix(ice,fire,step(1.5,beat));
        printColor+=vec3(1.8,2.8,3.)*exp(-180.*abs(tilt));
        color=mix(color,printColor,.86*(1.-smoothstep(.065,.093,t)));
    }
    if(power>0.){
        vec4 eye=inverse(projectionMatrix)*vec4(at*2.-1.,2.*depth-1.,1.);
        vec3 local=(inverse(modelViewMatrix)*eye).xyz/max(eye.w,.000001);
        float distanceFromEye=-eye.z/max(eye.w*uWorldScale,1.e-9);
        float sky=depth>.999999?1.:smoothstep(25.,74.,distanceFromEye);
        float crack=open*sky;
        color*=1.-.30*sky*power;
        color=mix(color,vec3(.014,.009,.069)+ice*hash(floor(h*270.))*.04,
                  (1.-smoothstep(lip,lip+.002,line))*crack);
        color+=crack*(ice*.8*exp(-seam*135.)+vec3(2.6)*exp(-seam*650.));
        // Reconstruct the ground in the blade's moving frame, then undo its travel.
        if(depth<.999999 && distanceFromEye<64.){
            float z=local.z+max(t,0.)*29.;
            float x=local.x;
            float groove=x-.95*jag(z*.8)-.28*jag(z*2.7)-.095*jag(z*9.);
            // Side fractures race toward the camera from behind the blade.
            float side=z+abs(x)*.86-2.2-1.9*jag(x*.93)-.55*jag(x*3.)-.18*jag(x*9.);
            float split=abs(x-.3*jag(z*2.7))-1.55-1.85*jag(z*.53+sign(x)*8.)-.17*z;
            float fault=min(abs(groove)+.65*smoothstep(.2,2.,-z),
                            min(.83*abs(side),abs(split)+.22+.15*jag(z*.87)));
            float wake=smoothstep(-6.,-2.,z)*(1.-smoothstep(-.7,.25,local.z))
                     *(1.-smoothstep(-.55,-.06,local.y))*power
                     *(1.-smoothstep(max(t,0.)*26.,max(t,0.)*26.+.8,abs(x)));
            float rim=.26+.17*jag(z*2.+x)+.09*jag(x*7.+z*3.);
            float edge=abs(fault-rim);
            color=mix(color,vec3(.022,.008,.026),wake*(1.-smoothstep(rim,rim+.13,fault)));
            color+=wake*(fire*1.4*exp(-edge*38.)+ice*.34*exp(-fault*28.)+fire*.085*exp(-edge*7.));
        }
    }
    color+=ice*(pressure*.36+spokes*power*.4)+vec3(1.9)*exp(-ring*255.)*power;
    color+=mix(ice,fire,.25)*snap*exp(-abs(tilt)*52.);
    outColor=vec4(color,1.);
}`,
  },
];

for (let i = -1; i < 4; i++) {
  const layer = add(
    'mesh',
    i < 0 ? 'Draw' : 'Blade' + i,
    i < 0 ? 0.025 : launch,
    i < 0 ? 0.195 : flight,
  );
  Object.assign(layer.mesh, { shape: 'cylinder', radius: 1, height: 1 });
  Object.assign(layer.material, { shaderId: 'edge', uniforms: { uBand: i } });
}
const sparks = add('particles', 'Embers', launch, flight);
Object.assign(sparks.emitter, {
  mode: 'continuous',
  count: 100,
  rate: 162,
  emissionWindow: 0.62,
  shape: 'sphere',
  radius: 1.05,
  lifetime: 0.23,
  size: 0.056,
  stretch: 2.8,
  speed: 7,
  gravity: -8,
});
Object.assign(sparks.material, { color: '#ffac48', intensity: 5 });
const light = add('light', 'EdgeLight', launch, flight);
Object.assign(light.light, { distance: 5.6, intensity: 3.8, decay: 2 });
light.material.color = '#5deaff';
light.curves['light.intensity'] = {
  domain: 'layer',
  interpolation: 'smooth',
  keys: [
    { time: 0, value: 9 },
    { time: 0.15, value: 3.8 },
    { time: 0.62, value: 3.1 },
    { time: flight, value: 0 },
  ],
};
const post = add('postprocess', 'Break', 0, doc.duration);
Object.assign(post.post, { mode: 'custom', stage: 'afterBloom', shaderId: 'rupture', strength: 1 });
const { blob } = await exportNativeEffect(parseDocument(doc), {
  position: [0, 2.2, -8],
  target: [0, 0, 0],
  fov: 50,
  aspect: 16 / 9,
});
await writeFile(
  new URL('../../../assets/effects/player/sword-wave.vfx3d', import.meta.url),
  new Uint8Array(await blob.arrayBuffer()),
);
