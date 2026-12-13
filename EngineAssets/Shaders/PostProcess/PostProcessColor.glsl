vec3 TonalTransform(vec3 color,int band)
{
    int i=band*5;
    vec3 c=max(color,vec3(0));
    c=max(mix(vec3(Luminance(c)),c,uPP.m_TonalGrading[i].xyz),vec3(0));
    c=max((c-0.18)*uPP.m_TonalGrading[i+1].xyz+0.18,vec3(0));
    c=pow(c,1.0/max(uPP.m_TonalGrading[i+2].xyz,vec3(0.01)));
    return max(c*uPP.m_TonalGrading[i+3].xyz+uPP.m_TonalGrading[i+4].xyz,vec3(0));
}

vec3 GradeColor(vec3 color,bool displayDomain)
{
    float pivot=displayDomain?0.5:0.18;
    vec3 c=(color-pivot)*uPP.m_Contrast+pivot;
    c=displayDomain?clamp(c,0.0,1.0):max(c,vec3(0));
    c=max(mix(vec3(Luminance(c)),c,uPP.m_Saturation),vec3(0));
    c=max(pow(c,1.0/max(uPP.m_GlobalGamma.xyz,vec3(0.01)))+uPP.m_GlobalOffset.xyz,vec3(0));
    if(uPP.m_GradingSettings.w>0.5)
    {
        float y=clamp(Luminance(displayDomain?c:ACESFilm(c)),0.0,1.0);
        float shadows=1.0-smoothstep(0.0,uPP.m_GradingSettings.y,y);
        float highlights=smoothstep(uPP.m_GradingSettings.z,1.0,y);
        c=TonalTransform(c,0)*shadows+TonalTransform(c,1)*(1.0-shadows-highlights)+TonalTransform(c,2)*highlights;
    }
    return c;
}

vec3 FilmicToneMap(vec3 hdr)
{
    vec3 color=ACESFilm(max(hdr,vec3(0)));
    vec4 film=uPP.m_FilmCurve[0];
    float white=uPP.m_FilmCurve[1].x;
    if(all(equal(film,vec4(0.88,0.55,0.26,0.0))) && white==0.04)return color;
    vec3 normalized=clamp((color-film.w)/max(1.0-(white-0.04)-film.w,0.01),0.0,1.0);
    float gray=ACESFilm(vec3(0.18)).x;
    float slope=max(film.x/0.88,0.01);
    float toe=max(film.y/0.55,0.01)*slope;
    float shoulder=slope/max(film.z/0.26,0.01);
    vec3 low=gray*pow(clamp(normalized/gray,0.0,1.0),vec3(toe));
    vec3 high=1.0-(1.0-gray)*pow(clamp((1.0-normalized)/(1.0-gray),0.0,1.0),vec3(shoulder));
    return mix(low,high,step(vec3(gray),normalized));
}

float LocalExposureCorrection(vec2 uv,vec3 hdr,float exposure)
{
    if(uPP.m_LocalExposure[0].x<0.5)return 0.0;
    vec4 settings=uPP.m_LocalExposure[0];
    if(settings.y==1.0 && settings.z==1.0 && settings.w==1.0)return 0.0;
    float center=texture(luminanceInput,uv).r*1.44269504089;
    float sum=0.0,weights=0.0;
    float aspect=float(textureSize(colorInput,0).y)/float(textureSize(colorInput,0).x);
    vec2 radius=uPP.m_LocalExposure[1].x*vec2(aspect,1.0);
    float range=max(uPP.m_LocalExposure[1].z,0.05);
    for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x)
    {
        vec2 p=clamp(uv+vec2(x,y)*radius,0.0,1.0);
        float v=texture(luminanceInput,p).r*1.44269504089;
        float w=exp2(-abs(v-center)/range-0.5*float(x*x+y*y));
        sum+=v*w;weights+=w;
    }
    float base=sum/max(weights,1e-6);
    float l=log2(max(Luminance(hdr),1e-6));
    float gray=log2(0.18);
    float k=base+exposure>gray?settings.y:settings.z;
    float target=gray+k*(base+exposure-gray)+settings.w*(l-base);
    float limit=uPP.m_LocalExposure[1].y;
    return clamp(target-(l+exposure),-limit,limit);
}

vec3 FlareSample(vec2 uv)
{
    if(any(lessThan(uv,vec2(0))) || any(greaterThan(uv,vec2(1))))return vec3(0);
    vec2 radial=uv-0.5;
    vec2 offset=radial*uPP.m_LensFlare[1].w;
    vec3 c=vec3(texture(bloomResult,clamp(uv+offset,0.0,1.0)).r,
        texture(bloomResult,uv).g,texture(bloomResult,clamp(uv-offset,0.0,1.0)).b);
    float lum=Luminance(c);
    return c*max(lum-uPP.m_LensFlare[0].z,0.0)/max(lum,1e-6);
}

vec3 LensFlare(vec2 uv)
{
    if(uPP.m_LensFlare[0].x<0.5 || uPP.m_LensFlare[0].y<=0.0)return vec3(0);
    vec2 flipped=1.0-uv;
    vec2 direction=(vec2(0.5)-flipped)*uPP.m_LensFlare[1].x;
    vec3 ghosts=vec3(0);float total=0;
    for(int i=0;i<8;++i)
    {
        if(i>=int(uPP.m_LensFlare[0].w))break;
        vec2 p=flipped+direction*float(i);
        float w=pow(max(1.0-length(p-0.5)*1.41421356,0.0),2.0);
        ghosts+=FlareSample(p)*w;total+=1.0;
    }
    vec2 axis=normalize(direction+vec2(1e-6));
    float haloRadius=uPP.m_LensFlare[1].y;
    float width=uPP.m_LensFlare[1].z;
    vec3 halo=vec3(0);
    for(int i=-1;i<=1;++i)
        halo+=FlareSample(flipped+axis*(haloRadius+float(i)*width))*(i==0?0.5:0.25);
    return (ghosts/max(total,1.0)+halo)*uPP.m_LensFlare[0].y;
}
