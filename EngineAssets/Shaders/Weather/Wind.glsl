#ifndef VANS_WEATHER_WIND_GLSL
#define VANS_WEATHER_WIND_GLSL
// Smooth local oscillators for branch and leaf response.
float WindWave(float x)
{
    float q = abs(2.0 * fract(x + 0.5) - 1.0);
    return 2.0 * q*q*(3.0-2.0*q) - 1.0;
}
float WindOscillation(float t, float phase)
{
    float a = WindWave(t + phase);
    float b = WindWave(0.689*t + 0.413*phase + 0.37);
    return (a + 0.4*a*b) / 1.4;
}
// Packed by VansWindSample::HorizontalHarmonics once for all vegetation.
struct WindHarmonics
{
    float offset[6];
    float gain[6];
    float inverseLength;
};
// Split the existing harmonics by wavelength, without sampling the field twice.
// The constant wave-vector test disappears during compilation.
vec2 WindGustXZ(vec3 root, WindHarmonics field, out vec2 broad)
{
    broad = vec2(0.);
    if (field.inverseLength == 0.) return vec2(0.);
    vec3 q = root * field.inverseLength;
    vec2 gust = vec2(0.);
#define VANS_WIND_MODE(i,kx,ky,kz,ax,ay,az,phase) \
    { const vec3 k = vec3(kx,ky,kz); \
      vec2 wave = vec2(ax,az) * (field.gain[i] * sin(6.28318530718 * (dot(q,k) + field.offset[i]))); \
      gust += wave; \
      if (dot(k,k) < 2.) broad += wave; }
#include "WindModes.glsl"
#undef VANS_WIND_MODE
    return gust;
}
#endif
