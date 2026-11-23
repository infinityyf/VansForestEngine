#version 450
layout(location=0) in vec2 position;
struct ProjectInstance { mat4 model; vec4 color; vec4 data; };
layout(std140,set=1,binding=0) uniform Parameters { vec4 tint; } parameters;
layout(std430,set=1,binding=1) readonly buffer Instances { ProjectInstance records[]; } instances;
layout(location=0) out vec4 vertexColor;
void main()
{
    ProjectInstance instance=instances.records[gl_InstanceIndex];
    gl_Position=instance.model*vec4(position+instance.data.xy,0,1);
    vertexColor=instance.color*parameters.tint;
}
