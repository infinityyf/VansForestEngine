#version 450
layout(location=0) flat in uint firstToken;
layout(set=0,binding=0,std430) buffer Output { uint fragments[]; } result;
void main() { atomicAdd(result.fragments[firstToken+uint(gl_PrimitiveID)],1u); }
