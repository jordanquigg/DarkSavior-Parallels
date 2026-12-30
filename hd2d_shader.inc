// Additional entry points compiled alongside gpu_shader.inc. All inputs
// come from this field. No history, delayed frames or CPU readback.
R"HLSL(
RWStructuredBuffer<uint> resolved:register(u5); // material | original RGB
RWStructuredBuffer<uint> lit:register(u6);      // Scale2x and horizontal focus pass
RWStructuredBuffer<uint> glow:register(u7);     // half the native grid

uint packRGB(uint3 rgb){return (rgb.x<<16)|(rgb.y<<8)|rgb.z;}
float luminance(float3 c){return dot(c,float3(.25,.63,.12));}
uint indexAt(int2 p){
    p=clamp(p,int2(0,0),int2(W,H)-1);
    return p.y*W+p.x;
}
[numthreads(8,8,1)]
void prepareScene(uint3 id:SV_DispatchThreadID){
    if(id.x>=W || id.y>=H)return;
    uint tag,info;
    uint3 rgb=composeScene(id.xy,tag,info);
    resolved[W*H+id.y*W+id.x]=info;
    resolved[id.y*W+id.x]=(tag<<24)|packRGB(rgb);
}

// Pool bright scenery over two native pixels, then convolve a 9x9
// Gaussian in shared memory. The four-cell apron keeps neighbouring
// workgroups independent. Neither lettering nor sprite whites emit light.
groupshared float3 emitters[256];
groupshared float3 horizontal[128];
static const float kernel[5]={.204164,.180174,.123832,.066282,.027631};
[numthreads(16,16,1)]
void glowPass(uint3 group:SV_GroupID,uint3 tid:SV_GroupThreadID,uint lane:SV_GroupIndex){
    int2 size=int2(W,H)/(2*int(S));
    int2 cell=int2(group.xy*8+tid.xy)-4;
    int2 origin=clamp(cell,0,size-1)*int(2*S);
    float3 sum=0;
    [loop] for(uint y=0;y<2*S;++y)
    [loop] for(uint x=0;x<2*S;++x){
        uint value=resolved[(origin.y+y)*W+origin.x+x];
        uint tag=value>>24;
        float3 c=float3(unpack8(value))/255;
        float energy=lerp(luminance(c),max(c.r,max(c.g,c.b)),.32);
        if(terrainTag(tag) || tag==Prop || tag==Plane)
            sum+=c*smoothstep(.64,.96,energy);
    }
    emitters[lane]=sum/(4*S*S);
    GroupMemoryBarrierWithGroupSync();
    if(tid.x<8){
        float3 row=emitters[lane+4]*kernel[0];
        [unroll] for(int i=1;i<=4;++i)row+=(emitters[lane+4-i]+emitters[lane+4+i])*kernel[i];
        horizontal[tid.y*8+tid.x]=row;
    }
    GroupMemoryBarrierWithGroupSync();
    if(tid.x>=8 || tid.y>=8)return;
    int2 dst=group.xy*8+tid.xy;
    if(any(dst>=size))return;
    uint centre=(tid.y+4)*8+tid.x;
    float3 light=horizontal[centre]*kernel[0];
    [unroll] for(int j=1;j<=4;++j)light+=(horizontal[centre-j*8]+horizontal[centre+j*8])*kernel[j];
    glow[dst.y*size.x+dst.x]=packRGB(uint3(saturate(light)*255+.5));
}
float3 glowAt(int2 p,int2 size){
    p=clamp(p,0,size-1);
    return float3(unpack8(glow[p.y*size.x+p.x]))/255;
}
float3 spill(int2 p){
    float2 uv=(float2(p)+.5)/(2*S)-.5;
    int2 at=int2(floor(uv)),size=int2(W,H)/(2*int(S));
    float2 f=frac(uv);
    return lerp(lerp(glowAt(at,size),glowAt(at+int2(1,0),size),f.x),
                lerp(glowAt(at+int2(0,1),size),glowAt(at+1,size),f.x),f.y);
}

// Inverse depth on a flat face varies linearly. Opposed samples cancel
// the slope of a flat floor or a steep ramp. Reject gaps, silhouettes
// and distant objects so they cannot cast black halos onto the floor.
float crease(int2 p,int2 stepSize,float z){
    uint a=indexAt(p-stepSize),b=indexAt(p+stepSize);
    if(!terrainTag(resolved[a]>>24) || !terrainTag(resolved[b]>>24))return 0;
    float2 d=float2(asfloat(closest[a]),asfloat(closest[b]))*z-1;
    return smoothstep(.003,.05,d.x+d.y)*(1-smoothstep(.06,.20,max(abs(d.x),abs(d.y))));
}
float ambient(int2 p,float z){
    int n=int(S);
    float small=crease(p,int2(3,0)*n,z)+crease(p,int2(0,3)*n,z);
    float wide=crease(p,int2(5,5)*n,z)+crease(p,int2(5,-5)*n,z);
    return .32*small+.18*wide;
}
float distanceAt(uint i){return float(resolved[W*H+i]&65535)*.125;}
float focusAmount(uint tag,float z){
    if(Focus<=0 || FocusDepth<=0 || tag==Protected || tag>=Actor)return 0;
    return Focus*smoothstep(1.055,1.55,z/FocusDepth);
}
// Two depth-aware Gaussian passes. A continuous radius measured in
// native pixels avoids duplicate images on high contrast distant edges.
float3 soften(int2 p,uint tag,float3 original,float z,bool horizontalPass){
    float3 total=original;
    float weight=1;
    int radius=int(3*S);
    [loop] for(int k=-radius;k<=radius;++k){
        if(k==0)continue;
        uint j=indexAt(p+(horizontalPass?int2(k,0):int2(0,k)));
        uint t=resolved[j]>>24;
        if(t==Protected || t>=Actor || (tag==Plane)!=(t==Plane))continue;
        float neighbour=distanceAt(j);
        float same=1-smoothstep(.045,.19,abs(neighbour-z)/z);
        float w=same*exp2(-.38*float(k*k)/float(S*S));
        uint sampleValue=horizontalPass?resolved[j]:lit[W*H+j];
        total+=float3(unpack8(sampleValue))*(w/255);
        weight+=w;
    }
    return total/weight;
}
[numthreads(8,8,1)]
void focusPass(uint3 id:SV_DispatchThreadID){
    if(id.x>=W || id.y>=H)return;
    uint i=id.y*W+id.x,original=resolved[i],tag=original>>24;
    float z=distanceAt(i);
    [branch] if(focusAmount(tag,z)>0){
        float3 c=soften(id.xy,tag,float3(unpack8(original))/255,z,true);
        original=packRGB(uint3(saturate(c)*255+.5));
    }
    lit[W*H+i]=original;
}

// Reconstruct the surface point on the camera ray. A luminaire warms
// the actual geometry inside its radius, even when the source itself
// is outside the view. Its visible halo stops at foreground objects.
float3 localLight(int2 p,float3 c,float z,uint tag){
    float2 ray=(float2(p)+.5-float2(W,H)*.5)/Projection;
    float3 pointOnSurface=float3(ray*z,z);
    float3 diffuse=0,halo=0;
    uint4 bins=lightBins[(p.y*8/H)*16+p.x*16/W];
    [loop] for(uint group=0;group*32<Sources;group++){
        uint bits=bins[group];
        [loop] while(bits!=0){
            uint j=group*32+firstbitlow(bits);
            bits&=bits-1;
            LocalLight l=lights[j];
            float3 d=pointOnSurface-l.centre.xyz;
            // A strip is a line segment in the world. Evaluate spill at the
            // closest point on it and its halo at the closest projected point.
            d-=l.axis.xyz*clamp(dot(d,l.axis.xyz)*l.axis.w,-1,1);
            float r2=dot(d,d)/(l.centre.w*l.centre.w);
            if(r2<1){
                float falloff=(1-r2)*(1-r2)/(1+3*r2);
                diffuse+=l.colour.rgb*falloff;
            }
            if(l.colour.w>0 && tag<Actor){
                float2 delta=ray*l.centre.z-l.centre.xy;
                float2 axis=l.axis.xy-ray*l.axis.z;
                float along=clamp(dot(delta,axis)/max(.001,dot(axis,axis)),-1,1);
                delta-=along*axis;
                float gap=dot(delta,delta)/(l.colour.w*l.colour.w);
                float visible=smoothstep(-30,-1,z-l.centre.z-along*l.axis.z);
                halo+=visible*l.colour.rgb*(.21*exp2(-1.6*gap)+.09*exp2(-.35*gap));
            }
        }
    }
    float level=smoothstep(.015,.16,luminance(c));
    return c+LocalLights*level*(1-c)*(diffuse*(.23+.72*c)+halo);
}
float exposed(int2 p){
    uint tag=resolved[indexAt(p)]>>24;
    return tag>Protected && tag<Actor?1:0;
}
float3 characterLight(int2 p,float3 c,uint tag){
    float h=(tag-Actor)/127.0;
    float facing=1-smoothstep(.16,.92,h);
    // Preserve the dark pixel outline. Light falls inside the silhouette
    // and its height follows the cel, including in a jump.
    float3 warm=float3(1,.88,.66);
    float l=luminance(c);
    float3 light=warm*.16*facing;
    [branch] if(RimLight>0){
        int n=int(S);
        float rim=.45*exposed(p-int2(0,n))+.35*exposed(p-n)+.20*exposed(p-int2(n,0));
        c+=RimLight*rim*(.18+.32*facing)*warm*(1-c)*smoothstep(.025,.32,l);
    }
    return c+KeyLight*(light*(1-c)*smoothstep(.025,.45,l)-c*.19*(1-facing));
}
float3 illuminate(int2 p,uint i,uint v){
    uint tag=v>>24;
    float3 c=float3(unpack8(v))/255;
    if(tag==Protected)return c;
    // Preserve fades to black and white and the outlines in the art.
    float l=luminance(c);
    float range=smoothstep(0,.18,l)*(1-smoothstep(.84,1,l));
    [branch] if(tag>=Actor)c=characterLight(p,c,tag);
    float z=distanceAt(i);
    float blur=focusAmount(tag,z);
    [branch] if(blur>0)c=lerp(c,soften(p,tag,c,z,false),blur);
    if(terrainTag(tag) && Scenery!=0 && z>0){
        float farAmount=FocusDepth>0?smoothstep(1.12,2.30,z/max(FocusDepth,1)):0;
        float facing=(float(tag-Terrain)-32)/32;
        float3 light=lerp(float3(.26,.22,.16),float3(.20,.17,.12),step(0,facing));
        c+=KeyLight*facing*light*c*(1-c)*1.85;
        [branch] if(Occlusion>0)c*=1-.42*Occlusion*ambient(p,z);
        c=lerp(c,float3(.60,.70,.81),.38*Haze*farAmount*range);
    }
    [branch] if(Sources>0 && z>0)c=localLight(p,c,z,tag);
    [branch] if(Bloom>0)c+=Bloom*.78*spill(p)*(1-c)*smoothstep(.0,.10,l);
    float3 cool=float3(-.052,-.009,.067),warm=float3(.072,.022,-.05);
    c+=Tone*range*(lerp(cool,warm,smoothstep(.17,.84,l))+.13*(l-.46));
    float coverage=(resolved[W*H+i]>>16)/255.0;
    c*=1-coverage*(.21+.66*Contact);
    float2 uv=(float2(p)+.5)/float2(W,H)*2-1;
    c*=1-.52*Vignette*smoothstep(.28,2,dot(uv,uv));
    return saturate(c);
}
[numthreads(8,8,1)]
void lightScene(uint3 id:SV_DispatchThreadID){
    if(id.x>=W || id.y>=H)return;
    uint i=id.y*W+id.x;
    float3 c=illuminate(id.xy,i,resolved[i]);
    if(Filter==2)lit[i]=packRGB(uint3(c*255+.5));
    else target[id.xy]=float4(c,1);
}
// Do edge comparisons on the original palette, even when a soft
// gradient gives neighbouring pixels slightly different final colours.
[numthreads(8,8,1)]
void scaleScene(uint3 id:SV_DispatchThreadID){
    if(id.x>=W || id.y>=H)return;
    int2 p=id.xy;
    uint i=id.y*W+id.x;
    uint a=indexAt(p-int2(1,0)),b=indexAt(p+int2(1,0));
    uint u=indexAt(p-int2(0,1)),d=indexAt(p+int2(0,1));
    uint l=resolved[a]&0xffffff,r=resolved[b]&0xffffff;
    uint t=resolved[u]&0xffffff,v=resolved[d]&0xffffff;
    bool corner=l!=r && t!=v;
    float4 e=float4(float3(unpack8(lit[i]))/255,1);
    float4 left=float4(float3(unpack8(lit[a]))/255,1);
    float4 right=float4(float3(unpack8(lit[b]))/255,1);
    target[p*2]=corner && l==t?left:e;
    target[p*2+int2(1,0)]=corner && r==t?right:e;
    target[p*2+int2(0,1)]=corner && l==v?left:e;
    target[p*2+1]=corner && r==v?right:e;
}
)HLSL"
