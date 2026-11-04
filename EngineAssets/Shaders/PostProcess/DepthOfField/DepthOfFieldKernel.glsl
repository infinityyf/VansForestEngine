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

float ComputeCoC(float linearDepth)
{
    float focalLengthMm = clamp(uDOF.focalLengthMm, 8.0, 300.0);
    float focusDistanceMm = max(uDOF.focusDistance * 1000.0, focalLengthMm + 1.0);
    float objectDistanceMm = max(linearDepth * 1000.0, focalLengthMm + 1.0);
    float apertureDiameterMm = focalLengthMm / max(uDOF.fStop, 0.7);
    float focusDenominatorMm = max(abs(focusDistanceMm - focalLengthMm), 1.0);
    float cocMm = abs(
        apertureDiameterMm * focalLengthMm *
        (focusDistanceMm - objectDistanceMm) /
        (objectDistanceMm * focusDenominatorMm));
    float viewportHeight = uDOF.invRenderHeight > 0.0 ? 1.0 / uDOF.invRenderHeight : 0.0;
    float cocPixels = cocMm / max(uDOF.sensorHeightMm, 1.0) * viewportHeight;
    return clamp(cocPixels, 0.0, uDOF.maxCoC);
}

