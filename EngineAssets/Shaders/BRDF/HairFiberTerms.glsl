// Cross-section terms shared by the scattering integrand and its directional sampler.
// Inputs: hair, h, so, co and cosT. Outputs: go, gt, f, a1, a2 and residual.
float go=asin(h), gt=asin(h*co/sqrt(1.55*1.55-so*so));
float f=HairFresnel(co*sqrt(1.0-h*h));
vec3 tr=exp(-hair.absorption*(2.0*cos(gt)/cosT));
vec3 a1=(1.0-f)*(1.0-f)*tr, a2=a1*tr*f;
vec3 residual=a2*tr*f/max(vec3(1e-6),vec3(1.0)-tr*f);
