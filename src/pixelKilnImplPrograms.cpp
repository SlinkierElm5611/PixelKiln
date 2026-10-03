//
// Created by Stefan Balta on 2026-09-21.
//

#include "pixelKilnImpl.h"

#include <cmath>
#include <stdexcept>
#include <utility>

#include "vulkanTranslate.h"

PixelKilnImpl::Program &PixelKilnImpl::getProgram(uint64_t program) {
    auto it = m_programs.find(program);
    if (it == m_programs.end()) {
        throw std::invalid_argument("PixelKiln: unknown program handle");
    }
    return it->second;
}

// Binding i of set 0 is uniformBindings[i], EMPTY entries leave a hole.
vk::DescriptorSetLayout PixelKilnImpl::createSetLayout(const UniformBindings &bindings, vk::ShaderStageFlags stages,
                                                       bool &pushDescriptors) {
    std::vector<vk::DescriptorSetLayoutBinding> layoutBindings;
    uint32_t counts[UNIFORM_BINDING_TYPE_COUNT] = {};
    for (size_t i = 0; i < bindings.size(); i++) {
        if (bindings[i] == UNIFORM_BINDING_TYPE_EMPTY) {
            continue;
        }
        vk::DescriptorSetLayoutBinding binding{};
        binding.binding = static_cast<uint32_t>(i);
        binding.descriptorType = toVkDescriptorType(bindings[i]);
        binding.descriptorCount = 1;
        binding.stageFlags = stages;
        if (++counts[bindings[i]] > DESCRIPTORS_PER_TYPE) {
            throw std::invalid_argument("PixelKiln: too many uniform bindings of one type in a program");
        }
        layoutBindings.push_back(binding);
    }
    pushDescriptors = !layoutBindings.empty() && layoutBindings.size() <= m_maxPushDescriptors;
    vk::DescriptorSetLayoutCreateInfo layoutInfo{};
    if (pushDescriptors) {
        layoutInfo.flags = vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR;
    }
    layoutInfo.bindingCount = static_cast<uint32_t>(layoutBindings.size());
    layoutInfo.pBindings = layoutBindings.data();
    return m_device.createDescriptorSetLayout(layoutInfo);
}

vk::ShaderModule PixelKilnImpl::createShaderModule(const Shader &shader) {
    if (!shader.spirv || shader.spirvSize == 0 || shader.spirvSize % 4 != 0) {
        throw std::invalid_argument("PixelKiln: shader needs SPIR-V code with a size in bytes that is a multiple of 4");
    }
    vk::ShaderModuleCreateInfo shaderModuleCreateInfo{};
    shaderModuleCreateInfo.codeSize = shader.spirvSize;
    shaderModuleCreateInfo.pCode = shader.spirv;
    return m_device.createShaderModule(shaderModuleCreateInfo);
}

uint64_t PixelKilnImpl::loadComputeProgram(const ComputeProgram &program, const char* debugName) {
    collectGarbage();
    if (program.pushConstantSize > m_physicalDeviceProperties.limits.maxPushConstantsSize) {
        throw std::invalid_argument("PixelKiln: push constant size is too large for this device");
    }
    Program loaded;
    loaded.type = PROGRAM_TYPE_COMPUTE;
    loaded.bindings = program.uniformBindings;
    loaded.pushConstantSize = program.pushConstantSize;
    loaded.pushConstantStages = vk::ShaderStageFlagBits::eCompute;
    vk::ShaderModule shaderModule = createShaderModule(program.computeShader);
    try {
        loaded.setLayout = createSetLayout(program.uniformBindings, vk::ShaderStageFlagBits::eCompute,
                                           loaded.pushDescriptors);
        vk::PushConstantRange pushConstantRange{loaded.pushConstantStages, 0, loaded.pushConstantSize};
        vk::PipelineLayoutCreateInfo layoutInfo{};
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &loaded.setLayout;
        if (loaded.pushConstantSize > 0) {
            layoutInfo.pushConstantRangeCount = 1;
            layoutInfo.pPushConstantRanges = &pushConstantRange;
        }
        loaded.pipelineLayout = m_device.createPipelineLayout(layoutInfo);

        vk::PipelineShaderStageCreateInfo shaderStageCreateInfo{};
        shaderStageCreateInfo.module = shaderModule;
        shaderStageCreateInfo.pName = "main";
        shaderStageCreateInfo.stage = vk::ShaderStageFlagBits::eCompute;
        shaderStageCreateInfo.pSpecializationInfo = nullptr;
        vk::ComputePipelineCreateInfo pipelineInfo{};
        pipelineInfo.stage = shaderStageCreateInfo;
        pipelineInfo.layout = loaded.pipelineLayout;
        loaded.pipeline = m_device.createComputePipeline(nullptr, pipelineInfo).value;
    } catch (...) {
        m_device.destroyShaderModule(shaderModule);
        m_device.destroyPipelineLayout(loaded.pipelineLayout);
        m_device.destroyDescriptorSetLayout(loaded.setLayout);
        throw;
    }
    m_device.destroyShaderModule(shaderModule);
    setDebugName(vk::ObjectType::ePipeline, reinterpret_cast<uint64_t>(static_cast<VkPipeline>(loaded.pipeline)), debugName);
    uint64_t handle = m_nextHandle++;
    m_programs[handle] = loaded;
    return handle;
}

// Dynamic in every raster pipeline, set by recordDrawState after every bind. The last RASTER_DEPTH_DYNAMIC_STATES only
// in pipelines with a depth target: one without has no depth state, and state the bound pipeline has static must not
// be set.
static constexpr vk::DynamicState RASTER_DYNAMIC_STATES[] = {
    vk::DynamicState::eViewport, vk::DynamicState::eScissor, vk::DynamicState::ePrimitiveTopology,
    vk::DynamicState::eCullMode, vk::DynamicState::eFrontFace, vk::DynamicState::eBlendConstants,
    vk::DynamicState::eDepthTestEnable, vk::DynamicState::eDepthWriteEnable, vk::DynamicState::eDepthCompareOp,
    vk::DynamicState::eDepthBiasEnable, vk::DynamicState::eDepthBias};
static constexpr uint32_t RASTER_DYNAMIC_STATE_COUNT = sizeof(RASTER_DYNAMIC_STATES) / sizeof(RASTER_DYNAMIC_STATES[0]);
static constexpr uint32_t RASTER_DEPTH_DYNAMIC_STATES = 5;

static_assert(BLEND_FACTOR_COUNT <= 16 && BLEND_OP_COUNT <= 8, "pipelineKey packs factors in 4 bits, ops in 3");

// Write mask (bits 0-3), alpha to coverage (4), blending (5) and, only while blending, the equation: src/dst color
// factor (6-9, 10-13), color op (14-16), src/dst alpha factor (17-20, 21-24), alpha op (25-27).
uint32_t PixelKilnImpl::pipelineKey(const ResolvedDrawState &state, bool hasColor) {
    uint32_t key = state.alphaToCoverage ? 1u << 4 : 0u;
    if (!hasColor) {
        return key;
    }
    key |= state.colorWriteMask;
    if (state.blendEnable) {
        const BlendEquation &equation = state.blendEquation;
        const bool colorFactors = equation.colorOp != BLEND_OP_MIN && equation.colorOp != BLEND_OP_MAX;
        const bool alphaFactors = equation.alphaOp != BLEND_OP_MIN && equation.alphaOp != BLEND_OP_MAX;
        key |= 1u << 5;
        key |= (colorFactors ? uint32_t(equation.srcColor) : 0u) << 6;
        key |= (colorFactors ? uint32_t(equation.dstColor) : 0u) << 10;
        key |= uint32_t(equation.colorOp) << 14;
        key |= (alphaFactors ? uint32_t(equation.srcAlpha) : 0u) << 17;
        key |= (alphaFactors ? uint32_t(equation.dstAlpha) : 0u) << 21;
        key |= uint32_t(equation.alphaOp) << 25;
    }
    return key;
}

void PixelKilnImpl::checkDrawState(const ResolvedDrawState &state, const Program &program) {
    if (topologyClass(state.topology) != topologyClass(program.drawDefaults.topology)) {
        throw std::invalid_argument("PixelKiln: a call's topology must draw the same kind of primitives (points, lines "
                                    "or triangles) as its program's");
    }
    toVkCullMode(state.cullMode);
    toVkFrontFace(state.frontFace);
    toVkCompareOp(state.depthCompare);
    const DepthBias &bias = state.depthBias;
    if (!std::isfinite(bias.constant) || !std::isfinite(bias.slope) || !std::isfinite(bias.clamp)) {
        throw std::invalid_argument("PixelKiln: depth bias must be finite");
    }
    if (bias.clamp != 0.0f && !m_depthBiasClamp) {
        throw std::invalid_argument("PixelKiln: this device can't clamp depth bias");
    }
    const BlendEquation &equation = state.blendEquation;
    toVkBlendFactor(equation.srcColor);
    toVkBlendFactor(equation.dstColor);
    toVkBlendOp(equation.colorOp);
    toVkBlendFactor(equation.srcAlpha);
    toVkBlendFactor(equation.dstAlpha);
    toVkBlendOp(equation.alphaOp);
    toVkColorComponents(state.colorWriteMask);
    if (state.blendEnable && !program.blendable) {
        throw std::invalid_argument("PixelKiln: a color format of the program can't be blended on this device");
    }
}

vk::Pipeline PixelKilnImpl::createRasterPipeline(const Program &program, const ResolvedDrawState &state) {
    const bool hasDepth = program.depthFormat != IMAGE_FORMAT_UNDEFINED;
    std::vector<vk::Format> colorFormats;
    for (ImageFormat format : program.colorFormats) {
        colorFormats.push_back(toVkFormat(format));
    }

    vk::PipelineShaderStageCreateInfo stages[2]{};
    stages[0].stage = vk::ShaderStageFlagBits::eVertex;
    stages[0].module = program.vertexModule;
    stages[0].pName = "main";
    stages[1].stage = vk::ShaderStageFlagBits::eFragment;
    stages[1].module = program.fragmentModule;
    stages[1].pName = "main";

    vk::PipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.vertexBindingDescriptionCount = static_cast<uint32_t>(program.vertexBindings.size());
    vertexInput.pVertexBindingDescriptions = program.vertexBindings.data();
    vertexInput.vertexAttributeDescriptionCount = static_cast<uint32_t>(program.vertexAttributes.size());
    vertexInput.pVertexAttributeDescriptions = program.vertexAttributes.data();

    // Topology, cull mode, front face, depth test/write/compare and depth bias are dynamic (see
    // RASTER_DYNAMIC_STATES), the values given here are ignored. The program's topology still decides the kind of
    // primitives its calls can draw.
    vk::PipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.topology = toVkTopology(program.drawDefaults.topology);

    // Viewport and scissor are dynamic, set by each call.
    vk::PipelineViewportStateCreateInfo viewportState{};
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    vk::PipelineRasterizationStateCreateInfo rasterization{};
    rasterization.polygonMode = vk::PolygonMode::eFill;
    rasterization.cullMode = toVkCullMode(state.cullMode);
    rasterization.frontFace = toVkFrontFace(state.frontFace);
    rasterization.lineWidth = 1.0f;

    vk::PipelineMultisampleStateCreateInfo multisample{};
    multisample.rasterizationSamples = toVkSampleCount(program.samples);
    multisample.alphaToCoverageEnable = state.alphaToCoverage;

    vk::PipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.depthTestEnable = state.depthTest;
    depthStencil.depthWriteEnable = state.depthWrite;
    depthStencil.depthCompareOp = toVkCompareOp(state.depthCompare);

    // One blend state for every color target, so independentBlend isn't needed.
    vk::PipelineColorBlendAttachmentState blend{};
    blend.blendEnable = state.blendEnable;
    blend.srcColorBlendFactor = toVkBlendFactor(state.blendEquation.srcColor);
    blend.dstColorBlendFactor = toVkBlendFactor(state.blendEquation.dstColor);
    blend.colorBlendOp = toVkBlendOp(state.blendEquation.colorOp);
    blend.srcAlphaBlendFactor = toVkBlendFactor(state.blendEquation.srcAlpha);
    blend.dstAlphaBlendFactor = toVkBlendFactor(state.blendEquation.dstAlpha);
    blend.alphaBlendOp = toVkBlendOp(state.blendEquation.alphaOp);
    blend.colorWriteMask = toVkColorComponents(state.colorWriteMask);
    std::vector<vk::PipelineColorBlendAttachmentState> blendAttachments(colorFormats.size(), blend);
    vk::PipelineColorBlendStateCreateInfo colorBlend{};
    colorBlend.attachmentCount = static_cast<uint32_t>(blendAttachments.size());
    colorBlend.pAttachments = blendAttachments.data();

    vk::PipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.dynamicStateCount = hasDepth ? RASTER_DYNAMIC_STATE_COUNT
                                              : RASTER_DYNAMIC_STATE_COUNT - RASTER_DEPTH_DYNAMIC_STATES;
    dynamicState.pDynamicStates = RASTER_DYNAMIC_STATES;

    vk::PipelineRenderingCreateInfo renderingInfo{};
    renderingInfo.colorAttachmentCount = static_cast<uint32_t>(colorFormats.size());
    renderingInfo.pColorAttachmentFormats = colorFormats.data();
    renderingInfo.depthAttachmentFormat = hasDepth ? toVkFormat(program.depthFormat) : vk::Format::eUndefined;

    vk::GraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.pNext = &renderingInfo;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = stages;
    pipelineInfo.pVertexInputState = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterization;
    pipelineInfo.pMultisampleState = &multisample;
    pipelineInfo.pDepthStencilState = hasDepth ? &depthStencil : nullptr;
    pipelineInfo.pColorBlendState = &colorBlend;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = program.pipelineLayout;
    // No VkPipelineCache: KosmicKrisp's hands back a pipeline built for another alphaToCoverage when two pipelines only
    // differ in it (Mesa 26.2.0-devel).
    return m_device.createGraphicsPipeline(nullptr, pipelineInfo).value;
}

vk::Pipeline PixelKilnImpl::rasterPipeline(Program &program, const ResolvedDrawState &state) {
    const uint32_t key = pipelineKey(state, !program.colorFormats.empty());
    if (key == program.baseKey) {
        return program.pipeline;
    }
    for (const PipelineVariant &variant : program.variants) {
        if (variant.key == key) {
            return variant.pipeline;
        }
    }
    program.variants.reserve(program.variants.size() + 1); // nothing throws once the pipeline exists
    vk::Pipeline pipeline = createRasterPipeline(program, state);
    program.variants.push_back({key, pipeline});
    setDebugName(vk::ObjectType::ePipeline, reinterpret_cast<uint64_t>(static_cast<VkPipeline>(pipeline)),
                 program.debugName.empty() ? nullptr : program.debugName.c_str());
    return pipeline;
}

void PixelKilnImpl::recordDrawState(vk::CommandBuffer commandBuffer, const Program &program,
                                    const ResolvedDrawState &state, const vk::Viewport &viewport,
                                    const vk::Rect2D &scissor, const float blendConstant[4]) {
    commandBuffer.setViewport(0, viewport);
    commandBuffer.setScissor(0, scissor);
    commandBuffer.setPrimitiveTopology(toVkTopology(state.topology));
    commandBuffer.setCullMode(toVkCullMode(state.cullMode));
    commandBuffer.setFrontFace(toVkFrontFace(state.frontFace));
    commandBuffer.setBlendConstants(blendConstant);
    if (program.depthFormat != IMAGE_FORMAT_UNDEFINED) {
        commandBuffer.setDepthTestEnable(state.depthTest);
        commandBuffer.setDepthWriteEnable(state.depthWrite);
        commandBuffer.setDepthCompareOp(toVkCompareOp(state.depthCompare));
        const DepthBias &bias = state.depthBias;
        commandBuffer.setDepthBiasEnable(bias.constant != 0.0f || bias.slope != 0.0f);
        commandBuffer.setDepthBias(bias.constant, bias.clamp, bias.slope);
    }
}

uint64_t PixelKilnImpl::loadRasterDrawProgram(const RasterDrawProgram &program, const char* debugName) {
    collectGarbage();
    const vk::PhysicalDeviceLimits &limits = m_physicalDeviceProperties.limits;
    if (program.colorFormats.empty() && program.depthFormat == IMAGE_FORMAT_UNDEFINED) {
        throw std::invalid_argument("PixelKiln: a raster draw program needs at least one color or depth target");
    }
    if (program.pushConstantSize > limits.maxPushConstantsSize) {
        throw std::invalid_argument("PixelKiln: push constant size is too large for this device");
    }
    if (program.colorFormats.size() > limits.maxColorAttachments) {
        throw std::invalid_argument("PixelKiln: too many color targets for this device");
    }
    bool blendable = true;
    for (ImageFormat format : program.colorFormats) {
        if (format == IMAGE_FORMAT_UNDEFINED || isDepthFormat(format)) {
            throw std::invalid_argument("PixelKiln: colorFormats must be color formats");
        }
        vk::FormatFeatureFlags required = vk::FormatFeatureFlagBits::eColorAttachment;
        if (program.blendEnable) {
            required |= vk::FormatFeatureFlagBits::eColorAttachmentBlend;
        }
        if ((formatFeatures(format) & required) != required) {
            throw std::invalid_argument("PixelKiln: color format can't be rendered (or blended) to on this device");
        }
        blendable = blendable && (formatFeatures(format) & vk::FormatFeatureFlagBits::eColorAttachmentBlend);
    }
    const bool hasDepth = program.depthFormat != IMAGE_FORMAT_UNDEFINED;
    if (hasDepth) {
        if (!isDepthFormat(program.depthFormat)) {
            throw std::invalid_argument("PixelKiln: depthFormat must be a depth format");
        }
        if (!(formatFeatures(program.depthFormat) & vk::FormatFeatureFlagBits::eDepthStencilAttachment)) {
            throw std::invalid_argument("PixelKiln: depth format can't be rendered to on this device");
        }
    }
    toVkSampleCount(program.samples);
    if (program.samples > 1) {
        for (ImageFormat format : program.colorFormats) {
            if (!(getSupportedSampleCounts(format) & program.samples)) {
                throw std::invalid_argument("PixelKiln: this device can't render the program's sample count to one "
                                            "of its color formats");
            }
        }
        if (hasDepth && !(getSupportedSampleCounts(program.depthFormat) & program.samples)) {
            throw std::invalid_argument("PixelKiln: this device can't render the program's sample count to its depth "
                                        "format");
        }
    }

    const VertexLayout &vertexLayout = program.vertexLayout;
    if (vertexLayout.buffers.size() > limits.maxVertexInputBindings ||
        vertexLayout.attributes.size() > limits.maxVertexInputAttributes) {
        throw std::invalid_argument("PixelKiln: too many vertex buffers or attributes for this device");
    }
    std::vector<vk::VertexInputBindingDescription> vertexBindings;
    for (size_t i = 0; i < vertexLayout.buffers.size(); i++) {
        if (vertexLayout.buffers[i].stride > limits.maxVertexInputBindingStride) {
            throw std::invalid_argument("PixelKiln: vertex buffer stride is too large for this device");
        }
        vk::VertexInputBindingDescription binding{};
        binding.binding = static_cast<uint32_t>(i);
        binding.stride = vertexLayout.buffers[i].stride;
        binding.inputRate = vertexLayout.buffers[i].perInstance ? vk::VertexInputRate::eInstance
                                                                : vk::VertexInputRate::eVertex;
        vertexBindings.push_back(binding);
    }
    std::vector<vk::VertexInputAttributeDescription> vertexAttributes;
    for (const VertexAttribute &attribute : vertexLayout.attributes) {
        if (attribute.buffer >= vertexLayout.buffers.size()) {
            throw std::invalid_argument("PixelKiln: vertex attribute refers to a vertex buffer that isn't in the layout");
        }
        if (attribute.location >= limits.maxVertexInputAttributes ||
            attribute.offset > limits.maxVertexInputAttributeOffset) {
            throw std::invalid_argument("PixelKiln: vertex attribute location or offset is too large for this device");
        }
        vk::VertexInputAttributeDescription description{};
        description.location = attribute.location;
        description.binding = attribute.buffer;
        description.format = toVkFormat(attribute.format);
        description.offset = attribute.offset;
        vertexAttributes.push_back(description);
    }

    Program loaded;
    loaded.type = PROGRAM_TYPE_RASTER_DRAW;
    loaded.bindings = program.uniformBindings;
    loaded.colorFormats = program.colorFormats;
    loaded.depthFormat = program.depthFormat;
    loaded.samples = program.samples;
    loaded.vertexBufferCount = static_cast<uint32_t>(vertexLayout.buffers.size());
    loaded.pushConstantSize = program.pushConstantSize;
    loaded.pushConstantStages = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;
    // The program's draw state is the default of its calls, checked like theirs (also where it's unused).
    ResolvedDrawState &defaults = loaded.drawDefaults;
    defaults.topology = program.topology;
    defaults.cullMode = program.cullMode;
    defaults.frontFace = program.frontFace;
    defaults.depthTest = program.depthTest;
    defaults.depthWrite = program.depthWrite;
    defaults.depthCompare = program.depthCompare;
    defaults.depthBias = program.depthBias;
    defaults.blendEnable = program.blendEnable;
    defaults.blendEquation = program.blendEquation;
    defaults.colorWriteMask = program.colorWriteMask;
    defaults.alphaToCoverage = program.alphaToCoverage;
    loaded.blendable = blendable;
    checkDrawState(defaults, loaded);
    loaded.vertexBindings = std::move(vertexBindings);
    loaded.vertexAttributes = std::move(vertexAttributes);
    loaded.debugName = debugName ? debugName : "";

    // The shader modules are kept for the pipelines built later for calls with other draw states.
    loaded.vertexModule = createShaderModule(program.vertexShader);
    try {
        loaded.fragmentModule = createShaderModule(program.fragmentShader);
        loaded.setLayout = createSetLayout(program.uniformBindings,
                                           vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
                                           loaded.pushDescriptors);
        vk::PushConstantRange pushConstantRange{loaded.pushConstantStages, 0, loaded.pushConstantSize};
        vk::PipelineLayoutCreateInfo layoutInfo{};
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &loaded.setLayout;
        if (loaded.pushConstantSize > 0) {
            layoutInfo.pushConstantRangeCount = 1;
            layoutInfo.pPushConstantRanges = &pushConstantRange;
        }
        loaded.pipelineLayout = m_device.createPipelineLayout(layoutInfo);
        loaded.pipeline = createRasterPipeline(loaded, loaded.drawDefaults);
    } catch (...) {
        destroyProgramObjects(m_device, loaded);
        throw;
    }
    loaded.baseKey = pipelineKey(loaded.drawDefaults, !loaded.colorFormats.empty());
    setDebugName(vk::ObjectType::ePipeline, reinterpret_cast<uint64_t>(static_cast<VkPipeline>(loaded.pipeline)), debugName);
    uint64_t handle = m_nextHandle++;
    m_programs[handle] = std::move(loaded);
    return handle;
}

void PixelKilnImpl::destroyProgramObjects(vk::Device device, const Program &program) {
    for (const PipelineVariant &variant : program.variants) {
        device.destroyPipeline(variant.pipeline);
    }
    device.destroyPipeline(program.pipeline);
    device.destroyPipelineLayout(program.pipelineLayout);
    device.destroyDescriptorSetLayout(program.setLayout);
    device.destroyShaderModule(program.vertexModule);
    device.destroyShaderModule(program.fragmentModule);
}

void PixelKilnImpl::unloadProgram(uint64_t program) {
    collectGarbage();
    Program unloaded = getProgram(program);
    m_programs.erase(program);
    vk::Device device = m_device;
    deferDestroy(unloaded.lastAllUse, 0, [device, unloaded]() { destroyProgramObjects(device, unloaded); });
}
