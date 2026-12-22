layout(local_size_x=8,local_size_y=8) in;
layout(set=0,binding=1,rgba8) uniform writeonly image2D previewOutput;
layout(push_constant) uniform PreviewParameters {
    vec4 rangeAndMapping;
    uvec4 view;
    uvec4 outputExtent;
} params;
void main() {
    ivec2 outputPixel=ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(outputPixel,ivec2(params.outputExtent.xy)))) return;
    ivec2 sourcePixel=clamp(ivec2((vec2(outputPixel)+0.5)*vec2(params.view.zw)/vec2(params.outputExtent.xy)),ivec2(0),ivec2(params.view.zw)-1);
    vec4 value=vec4(0);
#ifdef MULTISAMPLED
    for (uint sampleIndex=0;sampleIndex<params.outputExtent.z;++sampleIndex) value+=vec4(texelFetch(previewSource,sourcePixel,int(sampleIndex)));
    value/=float(params.outputExtent.z);
#else
    value=vec4(texelFetch(previewSource,sourcePixel,0));
#endif
#ifdef PREVIEW_FLOAT
    if (params.outputExtent.w!=0u) value=SSRReflection(value);
#endif
    if (params.view.x>0u) value=vec4(vec3(value[int(params.view.x)-1]),1.0);
    value.rgb=(value.rgb-params.rangeAndMapping.x)/(params.rangeAndMapping.y-params.rangeAndMapping.x);
    value.rgb=pow(max(value.rgb*exp2(params.rangeAndMapping.z),vec3(0)),vec3(1.0/params.rangeAndMapping.w));
    if (params.view.y!=0u) value.a=1.0;
    imageStore(previewOutput,outputPixel,clamp(value,0.0,1.0));
}
