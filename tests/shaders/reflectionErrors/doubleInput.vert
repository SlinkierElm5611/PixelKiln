// Expected error: vertex input 'position' has type dvec2, which no VertexFormat matches
#version 450

layout(location = 0) in dvec2 position;

void main()
{
    gl_Position = vec4(vec2(position), 0.0, 1.0);
}
