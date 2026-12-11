add_executable(ComputeBasic main.cpp)

target_link_libraries(ComputeBasic PRIVATE PixelKiln)

# REFLECT: scale.comp.reflect.h and gradient.comp.reflect.h describe each shader's bindings and workgroup size.
pixelkiln_add_shaders(ComputeBasic REFLECT shaders/scale.comp shaders/gradient.comp)
