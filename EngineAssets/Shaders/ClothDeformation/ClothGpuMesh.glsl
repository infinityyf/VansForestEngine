// Static topology uses vec4 words to keep the CPU/GPU layout independent of vec3 padding.
layout(std430,set=0,binding=0) readonly buffer ClothTopology { vec4 meshWords[]; };
layout(std430,set=0,binding=1) readonly buffer ClothPose { mat4 model;mat4 inverseModel;vec4 particles[]; };
layout(std430,set=0,binding=2) buffer ClothFrames { vec4 frames[]; };
layout(std430,set=0,binding=3) buffer ClothLocal { vec4 localPositions[]; };
layout(std430,set=0,binding=4) writeonly buffer ClothVertices { uint packedVertices[]; };
layout(std430,set=0,binding=5) writeonly buffer ClothCurrent { vec4 currentWorld[]; };
layout(std430,set=0,binding=6) writeonly buffer ClothPrevious { vec4 previousWorld[]; };

uvec4 Word(uint index) {return floatBitsToUint(meshWords[index]);}
uint Incidence(uint offset,uint index) {return Word(offset+index/4u)[index%4u];}
mat3 Rotation(uint particle) {return mat3(frames[particle*3u].xyz,frames[particle*3u+1u].xyz,frames[particle*3u+2u].xyz);}
vec3 Normalized(vec3 value,vec3 fallback)
{float magnitude=length(value);return magnitude>1.e-8?value/magnitude:fallback;}
mat3 SurfaceFrame(vec3 normal,vec3 tangent,mat3 fallback)
{
    if(dot(normal,normal)<1.e-14)normal=fallback[2];
    normal=normalize(normal);tangent-=normal*dot(tangent,normal);
    if(dot(tangent,tangent)<1.e-14)tangent=fallback[0]-normal*dot(fallback[0],normal);
    if(dot(tangent,tangent)<1.e-14)tangent=cross(normal,abs(normal.y)<.9?vec3(0,1,0):vec3(1,0,0));
    tangent=normalize(tangent);return mat3(tangent,cross(normal,tangent),normal);
}
