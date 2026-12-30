// HLSL for the D3D11 feature-level 11 compute path. Each workgroup owns
// one VDP1 span. Rank the spans in original draw order before dispatch,
// so thread scheduling cannot affect which surface wins at an overlap.
R"HLSL(
struct Quad {
    int2 a,b,c,d;
    uint src,w,h,mode;
    uint ctrl,color,limitX,limitY;
    int4 clipRect;
    uint4 light;
    uint overlap;
    float4 inverseZ;
    uint replacement;
    uint lightFacing;
    float3 receiver;
};
struct LocalLight { float4 centre; float4 colour; float4 axis; };
struct Row {
    uint control,mask,priority,ratio0,ratio1,types,cramBase,cc;
    int4 offset0,offset1;
};
cbuffer Params:register(b0) {
    uint W,H,S,Border;
    uint Light,Filter,Transparency,Count;
    float4 PlaneU,PlaneV;
    float2 Divisor,SkyOffset;
    float Lens,InverseSide;
    uint Overlaps,DialogueFont;
    uint First,Reserved,Scenery,SourceBorder;
    int4 RedMix,GreenMix,BlueMix;
    float KeyLight,RimLight,Contact,Occlusion;
    float LocalLights,Bloom,Haze,Tone;
    float Focus,Vignette,FocusDepth,Focal;
    float Projection;
    uint Sources,ExtendPlane,Pad1;
    LocalLight lights[128];
    uint4 lightBins[128];
};
StructuredBuffer<Quad> quads:register(t0);
StructuredBuffer<uint> spans:register(t1);
StructuredBuffer<uint> memory:register(t2);
StructuredBuffer<uint3> bg:register(t3);
StructuredBuffer<Row> lines:register(t4);
StructuredBuffer<uint> palette:register(t5);
Texture2D<float4> planeMap:register(t6);
Texture2D<float4> skyMap:register(t7);
StructuredBuffer<uint> artwork:register(t8);
SamplerState mapSampler:register(s0);
RWStructuredBuffer<uint> hits:register(u0);
RWTexture2D<unorm float4> target:register(u1);
RWStructuredBuffer<uint> meshHits:register(u2);
RWStructuredBuffer<uint> actorHits:register(u3);
RWStructuredBuffer<uint> closest:register(u4);

uint readByte(uint addr){
    return (memory[(addr&0x7ffff)>>2]>>((addr&3)*8))&255;
}
uint readWord(uint addr){return (readByte(addr)<<8)|readByte(addr+1);}
uint rawAt(Quad q,uint u,uint v,uint fmt){
    if((q.ctrl&16)!=0)u=q.w-1-u;
    // Only at a proven shared diagonal. A single guard texel closes
    // independent rounding of the two integer span coordinates at 4x.
    uint i=v*q.w+u;
    if(fmt<2){
        uint value=(readByte(q.src+(i>>1))>>((1-(i&1))*4))&15;
        [branch] if(value==0 && (q.ctrl&12582912)!=0){
            if((q.ctrl&4194304)!=0 && u>0)--i;
            if((q.ctrl&8388608)!=0 && u+1<q.w)++i;
            value=(readByte(q.src+(i>>1))>>((1-(i&1))*4))&15;
        }
        return value;
    }
    if(fmt<5) return readByte(q.src+i);
    return readWord(q.src+i*2);
}
int3 rgb5(uint a){return int3(a,a>>5,a>>10)&31;}

// Expand colour before interpolation. Sprite borders and row delimiters
// are transparent. World faces use index 15 as a real colour and repeat
// their edge texels so adjacent materials in VDP1 RAM never bleed in.
float4 artSample(Quad q,int2 at,bool world){
    if(world)at=clamp(at,int2(0,0),int2(q.w,q.h)-1);
    else if(any(at<0) || any(at>=int2(q.w,q.h)))return 0;
    uint index=rawAt(q,at.x,at.y,1);
    if(index==0 || (!world && index==15))return 0;
    return float4(rgb5(readWord(q.color*8+index*2)),1);
}
float contrast(float4 a,float4 b){
    return a.w!=b.w ? 48.0 : dot(abs(a.rgb-b.rgb),float3(0.30,0.52,0.18));
}
float4 artColour(Quad q,float2 uv,bool world,float sharpness){
    // Compare the two diagonals of each cell. Bias the footprint towards
    // the continuous one to join sloping contours without softening flat
    // edges. The bias goes to zero on the grid lines shared by cells.
    int2 p=int2(floor(uv));
    float2 f=frac(uv);
    float4 a=artSample(q,p,world), b=artSample(q,p+int2(1,0),world);
    float4 c=artSample(q,p+int2(0,1),world), d=artSample(q,p+1,world);
    if(a.w+b.w+c.w+d.w==0)return 0;
    if(sharpness<=0)return lerp(lerp(a,b,f.x),lerp(c,d,f.x),f.y);
    // Neighbouring cells distinguish a continuing slope from a lone
    // bright eye, buckle or sword highlight. Don't shave off those dots.
    float ad=4*contrast(a,d)+contrast(b,artSample(q,p+int2(0,-1),world))
               +contrast(b,artSample(q,p+int2(2,1),world))
               +contrast(c,artSample(q,p+int2(-1,0),world))
               +contrast(c,artSample(q,p+int2(1,2),world));
    float bc=4*contrast(b,c)+contrast(a,artSample(q,p+int2(1,-1),world))
               +contrast(a,artSample(q,p+int2(-1,1),world))
               +contrast(d,artSample(q,p+int2(2,0),world))
               +contrast(d,artSample(q,p+int2(0,2),world));
    float bias=sharpness*clamp(1.4*(ad-bc)/(ad+bc+4.0),-0.95,0.95);
    float4 w=float4(1-f.x,f.x,1-f.x,f.x)*float4(1-f.y,1-f.y,f.y,f.y);
    float shift=bias*(bias>0 ? min(w.x,w.w) : min(w.y,w.z));
    w+=float4(-shift,shift,shift,-shift);
    // Keep a narrow colour transition along inked edges.
    float peak=max(max(w.x,w.y),max(w.z,w.w));
    w=max(w-(world?0.40:0.32)*sharpness*peak,0);
    // Keep the exact coverage threshold and division order of HD
    // characters so enabling environment support cannot change a sprite.
    float4 s=w.x*a+w.y*b+w.z*c+w.w*d;
    if(s.w*2<dot(w,float4(1,1,1,1)))return 0;
    return float4(s.rgb/s.w,1);
}
// RGBA texture replacements pass through the same lighting, depth and
// colour path as a direct RGB555 texel. Filter premultiplied colours so
// invisible RGB at a sprite edge cannot introduce a dark fringe.
float4 packTap(uint base,int2 size,int2 p){
    p=clamp(p,0,size-1);
    uint texel=artwork[base+1+p.y*size.x+p.x];
    float alpha=(texel>>24)/255.0;
    return float4((uint3(texel,texel>>8,texel>>16)&255)*alpha,alpha);
}
uint packPixel(Quad q,float2 uv,int3 light){
    uint base=q.replacement&0x3fffffffu;
    uint dims=artwork[base];
    int2 size=int2(dims&65535,dims>>16);
    if((q.ctrl&16)!=0)uv.x=1.0-uv.x;
    if((q.replacement&0x40000000u)!=0)uv.y=(q.ctrl&32)!=0?0.0:1.0;
    float4 s;
    [branch] if((q.replacement&0x80000000u)!=0){
        s=packTap(base,size,int2(uv*size));
    }else{
        float2 at=uv*size-0.5;
        float2 f=frac(at);
        int2 p=int2(floor(at));
        s=lerp(lerp(packTap(base,size,p),packTap(base,size,p+int2(1,0)),f.x),
               lerp(packTap(base,size,p+int2(0,1)),packTap(base,size,p+1),f.x),f.y);
    }
    if(s.w<0.5)return 0;
    int3 rgb=clamp((int3(s.rgb/s.w+0.5)>>3)+light,0,31);
    return 32768|rgb.x|(rgb.y<<5)|(rgb.z<<10);
}
uint actorPixel(Quad q,float2 uv){
    [branch] if(q.replacement!=0)return packPixel(q,(uv+0.5)/float2(q.w,q.h),0);
    float4 s=artColour(q,uv,false,1);
    // Coverage is tested independently. Keep the original hard silhouette
    // and unpremultiply so no black fringe is introduced over bright water.
    if(s.w==0)return 0;
    uint3 rgb=uint3(s.rgb+0.5);
    return 32768|rgb.x|(rgb.y<<5)|(rgb.z<<10);
}
int3 shade(int3 a,int3 b,int i,int n){return a+(b-a)*i/max(1,n);}
int2 stepAt(int2 a,int2 b,int i,int n){
    int2 p=(b-a)*i;
    return a+sign(p)*((abs(p)*2+n)/(max(n,1)*2));
}
int lengthOf(int2 a){return max(abs(a.x),abs(a.y));}

uint worldPixel(Quad q,int2 pos,float2 uv,int3 light){
    // Integer spans decide coverage. Recover a continuous texture position
    // at the actual output pixel, including the extra VDP1 corner sample.
    // One inverse bilinear step from the span is enough for subpixel error.
    float2 ab=q.b-q.a,ad=q.d-q.a,twist=q.a-q.b+q.c-q.d;
    float2 du=ab+twist*uv.y,dv=ad+twist*uv.x;
    float det=du.x*dv.y-du.y*dv.x;
    float2 size=float2(q.w,q.h);
    float2 footprint=0;
    if(abs(det)>0.5){
        float2 error=float2(pos-q.a)-du*uv.x-ad*uv.y;
        float2 dx=float2(dv.y,-du.y)/det,dy=float2(-dv.x,du.x)/det;
        uv=saturate(uv+error.x*dx+error.y*dy);
        dx*=size;dy*=size;
        footprint=dot(dx,dx)>dot(dy,dy)?dx:dy;
    }
    if((q.ctrl&32)!=0){uv.y=1-uv.y;footprint.y=-footprint.y;}
    [branch] if(q.replacement!=0)return packPixel(q,uv,light);
    uv=uv*size-0.5;
    float width=length(footprint);
    float4 s;
    [branch] if(width>1.0){
        // At grazing angles average along the compressed dimension.
        float2 offset=footprint*(0.25*min(1.0,3.0/width)*saturate(width-1.0));
        s=0.5*(artColour(q,uv-offset,true,0)+artColour(q,uv+offset,true,0));
    }else s=artColour(q,uv,true,saturate(1.8-1.8*width));
    if(s.w<0.5)return 0;
    int3 rgb=clamp(int3(s.rgb/s.w+0.5)+light,0,31);
    return 32768|rgb.x|(rgb.y<<5)|(rgb.z<<10);
}

void put(Quad q,int2 p,uint z,uint color,bool detail,float iz,bool prepass){
    if(any(p<0))return;
    int2 v=detail?p/int(S):p;
    if(v.x>=int(W/S) || v.y>=int(H/S) || v.x>int(q.limitX) || v.y>int(q.limitY))return;
    if((q.ctrl&65536)!=0 && v.x>=int(Border) && v.x<352+int(Border))return;
    if((q.mode&1024)!=0) {
        bool inside=all(v>=q.clipRect.xy) && all(v<=q.clipRect.zw);
        if(inside==((q.mode&512)!=0))return;
    }
    bool mesh=(q.mode&256)!=0;
    if(mesh && Transparency==0 && ((v.x^v.y)&1)!=0)return;
    uint mult=detail?1:S;
    uint baseAddr=(p.y*W+p.x)*mult;
    if((q.mode&0x8001)!=0)baseAddr+=W*H;
    for(uint dy=0;dy<mult;dy++)for(uint dx=0;dx<mult;dx++){
        uint addr=baseAddr+dy*W+dx;
        // Only covered texels can occlude. Keep the game's ordering for
        // decals and near ties within the quantisation of a Saturn vertex.
        if(prepass){
            InterlockedMax(closest[addr],asuint(iz));
            continue;
        }
        [branch] if(iz>0){
            float nearZ=asfloat(closest[addr]);
            if(nearZ-iz>4.0*nearZ*iz)continue;
        }
        if(mesh && Transparency!=0)InterlockedMax(meshHits[addr],z|color);
        else if(q.overlap!=0 && (q.ctrl&15)==1 && (q.mode&0x8001)==0)
            InterlockedMax(actorHits[addr],z|color);
        else InterlockedMax(hits[addr],z|color);
    }
}

void spansPass(uint3 gid,uint lane,bool prepass){
    uint offset=First+gid.x+65535*gid.y;
    if(offset>=Count)return;
    uint rank=Reserved+gid.x;
    uint ref=spans[offset];
    Quad q=quads[ref>>16];
    if(prepass && q.inverseZ.x==0)return;
    int i=int(ref&65535);
    int n=max(lengthOf(q.d-q.a),lengthOf(q.c-q.b));
    // Draw a new soft footprint instead of sampling the native shadow
    // texels. Keep the command's original rank and clip tests, including
    // foreground scenery, and store coverage in its colour field.
    [branch] if(Contact>0 && (q.ctrl&0x20000000)!=0){
        float k=(q.ctrl&131072)!=0?1.0:float(S);
        float2 centre=(float2(q.a+q.c)+1)*(.5*k);
        float2 radius=(abs(q.c-q.a)+1)*float2(.63,.60)*k;
        int2 low=max(int2(0,0),int2(floor(centre-radius*1.38)));
        int2 high=min(int2(W,H),int2(ceil(centre+radius*1.38)));
        for(int y=low.y+i;y<high.y;y+=n+1)
        for(int x=low.x+int(lane);x<high.x;x+=64){
            float2 delta=(float2(x,y)+.5-centre)/radius;
            float r2=dot(delta,delta);
            float penumbra=exp2(-1.8*r2)*(1-smoothstep(.65,1.86,r2));
            float core=exp2(-8*dot(delta*float2(.68,1.3),delta*float2(.68,1.3)));
            uint alpha=uint(255*(.72*penumbra+.28*core)+.5);
            if(alpha!=0)put(q,int2(x,y),(rank+1)<<16,alpha,true,0,false);
        }
        return;
    }
    int2 a=stepAt(q.a,q.d,i,n),b=stepAt(q.b,q.c,i,n);
    int2 delta=b-a;
    int len=lengthOf(delta);
    bool major=abs(delta.x)>=abs(delta.y);
    bool yFirst=(q.ctrl&262144)!=0;
    bool detail=(q.ctrl&131072)!=0;
    int2 dir=sign(delta);
    int3 left=shade(rgb5(q.light.x),rgb5(q.light.w),i,n);
    int3 right=shade(rgb5(q.light.y),rgb5(q.light.z),i,n);
    uint v=i*q.h/(n+1);
    if((q.ctrl&32)!=0)v=q.h-1-v;
    uint fmt=(q.mode>>3)&7;
    uint endCode=fmt<2?15:fmt<5?255:32767;
    uint z=(rank+1)<<16;
    float2 edgeZ=lerp(q.inverseZ.xy,q.inverseZ.wz,float(i)/max(1,n));
    for(int k=int(lane);k<=len;k+=64) {
        // Integer Bresenham, including VDP1's extra corner pixel. Ties
        // round down on the minor axis, unlike the two outside edges.
        int l=max(len,1),minor=min(abs(delta.x),abs(delta.y));
        float iz=lerp(edgeZ.x,edgeZ.y,float(k)/l);
        uint boundary=(i==0?1u:0u)|(k==len?2u:0u)|(i==n?4u:0u)|(k==0?8u:0u);
        if(((q.ctrl>>24)&boundary)!=0)iz/=1.0+8.0*iz;
        int j=(k*minor*2+l-1)/(l*2);
        int2 p=a+dir*(major?int2(k,j):int2(j,k));
        bool extra=k<len && 2*(k+1)*minor>(2*j+1)*l;
        int2 corner=p+(yFirst?int2(0,dir.y):int2(dir.x,0));
        [branch] if((q.ctrl&2097152)!=0){
            float2 uv=float2(k,i)/float2(l,max(1,n));
            int3 light=(q.mode&4)!=0 ? shade(left,right,k,len)-16 : int3(0,0,0);
            [loop] for(int sampleIndex=0;sampleIndex<=(extra?1:0);++sampleIndex){
                int2 at=sampleIndex==0?p:corner;
                if(any(at<0) || any(at>=int2(W,H)))continue;
                uint colour=worldPixel(q,at,uv,light);
                if(colour!=0)put(q,at,z,colour,true,iz,prepass);
            }
            continue;
        }
        uint pixel=q.color;
        [branch] if((q.ctrl&1048576)!=0){
            float2 uv=(float2(k,i)+0.5)*float2(q.w,q.h)/float2(len+1,n+1)-0.5;
            if((q.ctrl&32)!=0)uv.y=q.h-1-uv.y;
            pixel=actorPixel(q,uv);
            if(pixel==0)continue;
        }else if((q.ctrl&15)<4){
            uint u=k*q.w/(len+1);
            uint r=rawAt(q,u,v,fmt);
            if(r==0 && (q.mode&64)==0)continue;
            if((q.mode&128)==0) {
                if(r==endCode)continue;
                // The end counter advances on distinct sampled texels,
                // including when a source pixel is magnified.
                uint count=0,last=0xffffffff;
                [loop] for(uint j=0;j<uint(k);j++){
                    uint t=j*q.w/(len+1);
                    if(t!=last && rawAt(q,t,v,fmt)==endCode){last=t;if(++count==2)break;}
                }
                if(count==2)continue;
            }
            if(fmt==1)pixel=readWord(q.color*8+r*2);
            else {
                uint mask=fmt<2?15:fmt==2?63:fmt==3?127:fmt==4?255:65535;
                pixel=(q.color&~mask)|(r&mask);
            }
        }
        if((q.mode&4)!=0 && (pixel&32768)!=0){
            int3 rgb=clamp(rgb5(pixel)+shade(left,right,k,len)-16,0,31);
            pixel=32768|rgb.x|(rgb.y<<5)|(rgb.z<<10);
        }
        if((q.mode&0x8003)==2 && (pixel&32768)!=0)pixel=32768|((pixel>>1)&0x3def);
        put(q,p,z,pixel,detail,iz,prepass);
        if(extra)put(q,corner,z,pixel,detail,iz,prepass);
    }
}

[numthreads(64,1,1)]
void depthPass(uint3 gid:SV_GroupID,uint lane:SV_GroupIndex){spansPass(gid,lane,true);}
[numthreads(64,1,1)]
void raster(uint3 gid:SV_GroupID,uint lane:SV_GroupIndex){spansPass(gid,lane,false);}

uint ownerOf(uint hit){
    uint rank=(hit>>16)-1;
    if(rank<Reserved)return rank;
    return spans[First+rank-Reserved]>>16;
}
uint completed(uint hit){
    if(hit==0)return 0;
    return ((ownerOf(hit)+1)<<16)|(hit&65535);
}
[numthreads(8,8,1)]
void compact(uint3 id:SV_DispatchThreadID){
    if(id.x>=W || id.y>=H)return;
    uint p=id.x+id.y*W;
    hits[p]=completed(hits[p]);
    hits[p+W*H]=completed(hits[p+W*H]);
    if(Transparency){
        meshHits[p]=completed(meshHits[p]);
        meshHits[p+W*H]=completed(meshHits[p+W*H]);
    }
    if(Overlaps)actorHits[p]=completed(actorHits[p]);
}

uint getPixel(uint base,uint effect){
    uint d=base&65535;
    if(effect>base){
        Quad fx=quads[ownerOf(effect)];
        if(Contact>0 && (fx.ctrl&0x20000000)!=0)return d;
        uint mode=fx.mode;
        uint p=effect&65535;
        if((mode&32768)!=0)d|=32768;
        else if((mode&3)==1){if((d&32768)!=0)d=32768|((d>>1)&0x3def);}
        else d=(d&p&32768)!=0?(p+d-((p^d)&0x8421))>>1:p;
    }
    return d;
}
uint3 unpack8(uint x){return uint3(x>>16,x>>8,x)&255;}
uint planeColour(uint2 p){
    // Invert the same centred lens as the 3D scene at each GPU sample.
    float2 xy=((float2(p)+0.5)/S-0.5-float2(176+Border,120))*Lens;
    float depth=Divisor.x+Divisor.y*xy.y;
    float3 colour;
    [branch] if(depth<=0){
        float2 cloud=xy+SkyOffset;
        cloud.y=clamp(cloud.y-128,0.5,127.5);
        colour=skyMap.SampleLevel(mapSampler,cloud/float2(512,128),0).rgb;
    }else{
        float3 ray=float3(xy,1.0)/max(depth,0.001);
        float2 pos=float2(dot(PlaneU.xyz,ray),dot(PlaneV.xyz,ray));
        float2 uv=(pos+float2(PlaneU.w,PlaneV.w))*InverseSide;
        // Analytic derivatives of the perspective divide. Only the map
        // is filtered, so foreground colours cannot bleed into it.
        float stepSize=Lens*InverseSide*ray.z/S;
        float2 dx=stepSize*float2(PlaneU.x,PlaneV.x);
        float2 dy=stepSize*(float2(PlaneU.y,PlaneV.y)-pos*Divisor.y);
        colour=planeMap.SampleGrad(mapSampler,uv,dx,dy).rgb;
    }
    uint3 rgb=uint3(colour*255+0.5);
    return (rgb.x<<16)|(rgb.y<<8)|rgb.z;
}
uint3 resolveColour(uint2 v,uint d,uint3 b,out bool visible){
    visible=false;
    Row r=lines[v.y];
    uint top=b.x>>24, second=b.y>>24;
    uint3 rgb=unpack8(b.x), behind=unpack8(b.y);
    uint flags=b.z,ratio=flags>>8;
    if(d!=0 && (flags&8)==0){
        uint control=r.control;
        uint pr=0,cc=0,m=1,dc=1;
        uint3 color;
        if((control&32)!=0 && (d&32768)!=0)color=uint3(rgb5(d))<<3;
        else {
            if((control&15)>=8)d&=255;
            dc=d&r.mask;
            pr=(d>>(r.types&255))&((r.types>>8)&255);
            cc=(d>>((r.types>>16)&255))&(r.types>>24);
            uint col=palette[(dc+r.cramBase)&2047];
            m=col>>24;
            color=unpack8(col);
        }
        uint priority=dc==0?0:(r.priority>>(pr*4))&7;
        if(priority>0 && priority>=top){
            visible=true;
            behind=rgb;
            rgb=color;
            uint test=(control>>12)&3, threshold=(control>>8)&7;
            bool blend=test==0?priority<=threshold:test==1?priority==threshold:test==2?priority>=threshold:m!=0;
            flags=blend?r.cc:(r.cc&~1u);
            ratio=((cc<4?r.ratio0:r.ratio1)>>((cc&3)*8))&31;
        }else if(priority>0 && priority>=second)behind=color;
    }
    if((flags&1)!=0)rgb=(r.cc&8)!=0?min(rgb+behind,255u):((rgb*(32-ratio)+behind*ratio)>>5);
    if((flags&2)!=0){
        int3 offset=(flags&4)!=0?int3(r.offset0.w,r.offset1.xy):r.offset0.xyz;
        rgb=uint3(clamp(int3(rgb)+offset,0,255));
    }
    return rgb;
}

uint overlapMask(uint sampleRank){
    if(sampleRank==0)return 0;
    return quads[ownerOf(sampleRank)].overlap;
}
bool sharedCorner(int2 p,float z,Quad q){
    return (all(p==q.a) && z==q.inverseZ.x) || (all(p==q.b) && z==q.inverseZ.y) ||
           (all(p==q.c) && z==q.inverseZ.z) || (all(p==q.d) && z==q.inverseZ.w);
}
// A T junction need not have matching span counts on both sides. Only
// repair an uncovered sample bracketed by two faces with a shared 3D
// corner and nearly equal surface depth. Never bridge a cutout in a
// single texture, a sprite, a railing silhouette or a gap wider than
// one native pixel. Reads are from the immutable raster, never feedback.
uint joinAt(uint p,int stride){
    uint left=0,right=0;
    int l=0,r=0;
    [loop] for(int k=1;k<=int(S);++k){
        if((left&65535)==0){l=k;left=hits[p-stride*k];}
        if((right&65535)==0){r=k;right=hits[p+stride*k];}
        if((left&65535)!=0 && (right&65535)!=0)break;
    }
    if((left&65535)==0 || (right&65535)==0 || l+r>int(S)+1)return 0;
    float a=asfloat(closest[p-stride*l]),b=asfloat(closest[p+stride*r]);
    if(a<=0 || b<=0 || abs(a-b)>12*a*b)return 0;
    uint u=ownerOf(left),v=ownerOf(right);
    if(u==v)return 0;
    Quad x=quads[u],y=quads[v];
    if(x.inverseZ.x==0 || y.inverseZ.x==0)return 0;
    if(((x.ctrl|y.ctrl)&12582912)!=0 ||
       sharedCorner(x.a,x.inverseZ.x,y) || sharedCorner(x.b,x.inverseZ.y,y) ||
       sharedCorner(x.c,x.inverseZ.z,y) || sharedCorner(x.d,x.inverseZ.w,y))
        return l<=r?left:right;
    return 0;
}
uint scenePixel(uint2 p,uint i,uint base,uint effect,out uint surface,out uint overlay){
    // The first command is often a full-screen zero-colour clear, so
    // test the covered colour rather than its nonzero span rank.
    [branch] if(Scenery && S>1 && (base&65535)==0 && p.x>=S && p.x+S<W && p.y>=S && p.y+S<H){
        uint join=joinAt(i,1);
        if(join==0)join=joinAt(i,int(W));
        if(join!=0)base=join;
    }
    // The original draw rank still wins everywhere except at a marked
    // actor/face intersection. Include the actor's own ground shadow.
    [branch] if(Overlaps!=0){
        uint actor=actorHits[i];
        [branch] if(base==0)base=actor;
        else if(actor!=0 || effect>base){
            uint mask=overlapMask(base);
            if(effect>base && (mask&overlapMask(effect))!=0)effect=0;
            if(actor!=0 && ((actor>base)!=((mask&overlapMask(actor))!=0)))base=actor;
        }
    }
    surface=base;
    overlay=effect>base?effect:0;
    return getPixel(base,effect);
}
// Only colour that won both the VDP1 overlap test and the VDP2 priority
// test can be lit. The original compositor discards this extra output.
static const uint Protected=0,Prop=1,Plane=2,Terrain=64,Actor=128;
bool terrainTag(uint tag){return tag>=Terrain && tag<Actor;}
uint material(uint2 p,uint flags,bool visible,uint surface,uint overlay){
    if((flags&64)!=0)return Protected;
    if(!visible)return (flags&16)!=0?Plane:Protected;
    if(overlay!=0){
        Quad fx=quads[ownerOf(overlay)];
        if((fx.ctrl&524288)==0)return Protected;
    }
    if(surface==0)return Protected;
    Quad q=quads[ownerOf(surface)];
    if((q.ctrl&524288)==0)return Protected;
    if((q.ctrl&0x10000000)!=0){
        // Relative height in the visible cel, stable across resolution,
        // mirroring, a change of costume and a half-step camera pose.
        int y=(q.ctrl&131072)!=0?int(p.y):int(p.y/S);
        int top=min(q.a.y,q.d.y),height=abs(q.d.y-q.a.y)+1;
        return Actor+uint(127*saturate((y-top+0.5)/height)+0.5);
    }
    return q.inverseZ.x>0?Terrain+q.lightFacing:Prop;
}
// Pack the receiver's camera distance and optional soft shadow together.
// This depth never participates in the Saturn draw order.
uint receiverInfo(uint2 p,uint tag,uint surface,uint overlay){
    if(tag==Protected)return 0;
    float z=0;
    if(tag==Plane){
        if(Lens>0){
            float y=((p.y+.5)/S-120.5)*Lens;
            z=2*Focal/max(.01,Divisor.x+Divisor.y*y);
        }
    }else if(surface!=0){
        float inv=0;
        if(terrainTag(tag))inv=asfloat(closest[p.y*W+p.x]);
        else inv=dot(float3(p,1),quads[ownerOf(surface)].receiver);
        if(inv>0)z=1/inv;
    }
    uint info=uint(min(65535.0,z*8+.5));
    [branch] if(Contact>0 && overlay!=0){
        if((quads[ownerOf(overlay)].ctrl&0x20000000)!=0)info|=(overlay&255)<<16;
    }
    return info;
}
uint3 composeScene(uint2 p,out uint tag,out uint info){
    uint i=p.y*W+p.x, base=hits[i], effect=hits[i+W*H];
    uint2 v=p/S;
    uint3 b=bg[v.y*(352+2*SourceBorder)+v.x+(SourceBorder-Border)];
    // Only an empty, black back screen has both priority and colour zero.
    // Continue the repeating floor underneath sprites at its original edge.
    if(ExtendPlane!=0 && b.x==0)b.z|=16u;
    // Restore the translucent panel only under recognised native glyphs.
    // Keep the scene at its real render resolution behind the lettering.
    if(DialogueFont!=0 && (b.z&64)!=0){b.x&=0xff000000u;b.z|=1u;}
    [branch] if(Lens>0 && (b.z&48)!=0){
        uint colour=planeColour(p);
        if((b.z&16)!=0)b.x=(b.x&0xff000000u)|colour;
        else b.y=(b.y&0xff000000u)|colour;
    }
    uint surface,overlay;
    bool visible;
    uint pixel=scenePixel(p,i,base,effect,surface,overlay);
    uint3 rgb=resolveColour(v,pixel,b,visible);
    tag=material(p,b.z,visible,surface,overlay);
    info=receiverInfo(p,tag,surface,overlay);
    // Saturn mesh commands share one alternating mask. Resolve its covered
    // and uncovered samples at the SAME position, retaining the rank of
    // sprites and shadows on both. Adjacent mesh tiles cannot double-tint
    // a shared edge. Blend after palette lookup and background priority.
    [branch] if(Transparency!=0){
        uint covered=max(base,meshHits[i]);
        uint fx=max(effect,meshHits[i+W*H]);
        [branch] if(covered!=base || fx!=effect){
            // Join gaps and resolve actor overlaps separately in each
            // phase. A repaired floor must not hide an actual mesh texel.
            pixel=scenePixel(p,i,covered,fx,surface,overlay);
            uint3 front=resolveColour(v,pixel,b,visible);
            if(material(p,b.z,visible,surface,overlay)==Protected)tag=Protected;
            rgb=(rgb+front+1u)>>1;
        }
    }
    if(RedMix.w!=0){
        int3 mix=int(rgb.x)*RedMix.xyz+int(rgb.y)*GreenMix.xyz+int(rgb.z)*BlueMix.xyz;
        rgb=uint3(clamp((mix+128)>>8,0,255));
    }
    return min((rgb*Light+50)/100,255u);
}
uint3 compose(uint2 p){
    uint ignored,info;
    return composeScene(p,ignored,info);
}

[numthreads(8,8,1)]
void composite(uint3 id:SV_DispatchThreadID){
    uint2 p=id.xy;
    if(p.x>=W || p.y>=H)return;
    uint3 e=compose(p);
    if(Filter!=2){target[p]=float4(float3(e)/255,1);return;}
    uint3 a=compose(uint2(max(1u,p.x)-1,p.y));
    uint3 b=compose(uint2(min(W-1,p.x+1),p.y));
    uint3 u=compose(uint2(p.x,max(1u,p.y)-1));
    uint3 d=compose(uint2(p.x,min(H-1,p.y+1)));
    bool corner=any(a!=b)&&any(u!=d);
    target[p*2]=float4(float3(corner && all(a==u)?a:e)/255,1);
    target[p*2+uint2(1,0)]=float4(float3(corner && all(b==u)?b:e)/255,1);
    target[p*2+uint2(0,1)]=float4(float3(corner && all(a==d)?a:e)/255,1);
    target[p*2+1]=float4(float3(corner && all(b==d)?b:e)/255,1);
}
)HLSL"
