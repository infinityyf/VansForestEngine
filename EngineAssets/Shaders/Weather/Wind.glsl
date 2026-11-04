#ifndef VANS_WEATHER_WIND_GLSL
#define VANS_WEATHER_WIND_GLSL
// Shared spatial phase travels downwind. Consumer response parameters are
// independent of the environment's metres/second value.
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
float WindSpatialPhase(vec3 p, vec3 direction, float time)
{
    return dot(p, direction) * 0.25 - time * 0.18;
}
vec3 WindGrassForce(vec3 p, vec3 direction, float speed, float time)
{
    float phase = WindSpatialPhase(p, direction, time);
    float wave = WindOscillation(time * 0.13, phase);
    float detail = WindOscillation(time * 0.43, phase * 1.71);
    vec3 side = vec3(-direction.z, 0.0, direction.x);
    return speed * (direction * (0.65 + 0.25*wave) + side * (0.1*detail));
}
#endif
