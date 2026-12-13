const vec2 kSampleOffsets[16] = vec2[](
    vec2( 1.000,  0.000),
    vec2( 0.707,  0.707),
    vec2( 0.000,  1.000),
    vec2(-0.707,  0.707),
    vec2(-1.000,  0.000),
    vec2(-0.707, -0.707),
    vec2( 0.000, -1.000),
    vec2( 0.707, -0.707),
    vec2( 0.500,  0.250),
    vec2(-0.250,  0.500),
    vec2(-0.500, -0.250),
    vec2( 0.250, -0.500),
    vec2( 0.866,  0.500),
    vec2(-0.500,  0.866),
    vec2(-0.866, -0.500),
    vec2( 0.500, -0.866)
);

float ComputeSignedCoC(float linearDepth)
{
    float focalLengthMm = clamp(uDOF.focalLengthMm, 0.01, 100000.0);
    float focusDistanceMm = max(uDOF.focusDistance * 1000.0, focalLengthMm + 1.0);
    float objectDistanceMm = max(linearDepth * 1000.0, focalLengthMm + 1.0);
    float apertureDiameterMm = focalLengthMm / max(uDOF.fStop, 0.7);
    float focusDenominatorMm = max(abs(focusDistanceMm - focalLengthMm), 1.0);
    float cocMm = (
        apertureDiameterMm * focalLengthMm *
        (focusDistanceMm - objectDistanceMm) /
        (objectDistanceMm * focusDenominatorMm));
    float viewportHeight = uDOF.invRenderHeight > 0.0 ? 1.0 / uDOF.invRenderHeight : 0.0;
    // 薄透镜公式得到弥散圆直径，采样偏移使用半径。
    float cocPixels = 0.5 * cocMm / max(uDOF.sensorHeightMm, 1.0) * viewportHeight;
    return clamp(cocPixels, -uDOF.maxCoC, uDOF.maxCoC);
}
float ComputeCoC(float linearDepth){return abs(ComputeSignedCoC(linearDepth));}

vec2 ApertureOffset(int index,int count)
{
    float angle=2.39996323*(float(index)+0.5);
    float r=sqrt((float(index)+0.5)/float(count));
    float blades=float(clamp(uDOF.apertureBlades,3,12));
    float sector=6.28318530718/blades;
    float edge=cos(3.14159265359/blades)/max(cos(mod(angle+sector*0.5,sector)-sector*0.5),0.01);
    r*=mix(edge,1.0,clamp(uDOF.apertureRoundness,0.0,1.0));
    return vec2(cos(angle)*uDOF.anamorphism,sin(angle)/max(uDOF.anamorphism,0.25))*r;
}

