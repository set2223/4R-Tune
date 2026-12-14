#include "renderer.hpp"
#include "artwork.hpp"
#include "platform.hpp"
#include "startup_log.hpp"

#include <csetjmp>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <malloc.h>
#include <type_traits>

extern "C" {
extern NvServiceType __nx_nv_service_type;
extern const unsigned char stage1_panel_vert[], stage1_panel_vert_end[];
extern const unsigned char stage1_panel_frag[], stage1_panel_frag_end[];
[[noreturn]] void __real_diagAbortWithResult(Result result);
}

namespace {

// deko3d 0.5.0 routes errors from its object constructors here after
// releasing the partial object. Keep this boundary on the synchronous
// initialization path, before any application render commands are submitted.
constexpr u32 DekoResultModule = 359;
thread_local std::jmp_buf gpuInitReturn;
thread_local bool gpuInitActive = false;
thread_local Result gpuInitError = 0;
thread_local const char* gpuStep = "outside deko3d";
thread_local bool gpuTrace = false;

template<class Call>
auto traceDk(bool trace, const char* name, Call call) {
    gpuStep = name;
    gpuTrace = trace;
    if (trace)
        stage1::logLine("%s begin", name);
    using Value = decltype(call());
    if constexpr (std::is_void_v<Value>) {
        call();
        if (trace)
            stage1::logLine("%s returned (void)", name);
    } else {
        const auto value = call();
        if (trace) {
            if constexpr (std::is_same_v<Value, DkResult>)
                stage1::logLine("%s DkResult=0x%08X", name, static_cast<u32>(value));
            else if constexpr (std::is_pointer_v<Value>)
                stage1::logLine("%s returned %s", name, value ? "non-null" : "null");
            else
                stage1::logLine("%s returned 0x%llX", name, static_cast<unsigned long long>(value));
        }
        gpuStep = "outside deko3d";
        gpuTrace = false;
        return value;
    }
    gpuStep = "outside deko3d";
    gpuTrace = false;
}

#define DK_START(fn, ...) traceDk(true, #fn, [&] { return fn(__VA_ARGS__); })
#define DK_FRAME(fn, ...) traceDk(trace, #fn, [&] { return fn(__VA_ARGS__); })

} // namespace

// The installed Deko build reports several libnx failures as DkResult_Fail.
// Capture the original Result before Deko converts it.
#define TRACE_LIBNX_RESULT(fn, params, args) \
    extern "C" Result __real_##fn params; \
    extern "C" Result __wrap_##fn params { \
        const Result result = __real_##fn args; \
        if (gpuTrace || R_FAILED(result)) \
            stage1::logLine("%s in %s Result=0x%08X", #fn, gpuStep, result); \
        return result; \
    }

TRACE_LIBNX_RESULT(nvGpuInit, (), ())
TRACE_LIBNX_RESULT(nvFenceInit, (), ())
TRACE_LIBNX_RESULT(nvMapInit, (), ())
TRACE_LIBNX_RESULT(nvAddressSpaceCreate, (NvAddressSpace* space, u32 size), (space, size))
TRACE_LIBNX_RESULT(nwindowSetDimensions, (NWindow* window, u32 width, u32 height), (window, width, height))
TRACE_LIBNX_RESULT(nwindowConfigureBuffer, (NWindow* window, s32 slot, NvGraphicBuffer* buffer), (window, slot, buffer))
TRACE_LIBNX_RESULT(nwindowSetTransform, (NWindow* window, u32 transform), (window, transform))
TRACE_LIBNX_RESULT(nwindowSetSwapInterval, (NWindow* window, u32 interval), (window, interval))
TRACE_LIBNX_RESULT(nwindowDequeueBuffer, (NWindow* window, s32* slot, NvMultiFence* fence), (window, slot, fence))
TRACE_LIBNX_RESULT(nwindowQueueBuffer, (NWindow* window, s32 slot, const NvMultiFence* fence), (window, slot, fence))

#undef TRACE_LIBNX_RESULT

extern "C" [[noreturn]] void __wrap_diagAbortWithResult(Result result) {
    const bool recovery = gpuInitActive && R_MODULE(result) == DekoResultModule;
    stage1::logAbort(result, gpuStep, recovery);
    if (recovery) {
        gpuInitError = result;
        std::longjmp(gpuInitReturn, 1);
    }
    __real_diagAbortWithResult(result);
}

namespace stage1 {
namespace {

constexpr u32 SharedFlags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
constexpr u32 VertexFlags = DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuUncached;
constexpr u32 aligned(u32 bytes, u32 alignment) {
    return (bytes + alignment - 1) & ~(alignment - 1);
}

void debugCallback(void*, const char* context, DkResult result, const char* message) {
    logLine("deko3d callback step=%s context=%s DkResult=0x%08X message=%s",
        gpuStep, context ? context : "", static_cast<u32>(result), message ? message : "");
}

bool useNvService(NvServiceType type) {
    __nx_nv_service_type = type;
    const char* name = type == NvServiceType_Factory ? "nvdrv:t" : "nvdrv:s";
    logLine("nvInitialize begin service=%s type=%u", name, static_cast<u32>(type));
    const Result rc = nvInitialize();
    logLine("nvInitialize service=%s Result=0x%08X", name, rc);
    // Leave the matching NV service referenced for dkDeviceCreate.
    return R_SUCCEEDED(rc);
}

} // namespace

bool Renderer::initialize(NWindow* window) {
    if (!useNvService(NvServiceType_Factory) && !useNvService(NvServiceType_System))
        return false;
    nvProbe_ = true;
    logLine("NV active service=%s", __nx_nv_service_type == NvServiceType_Factory ? "nvdrv:t" : "nvdrv:s");
    logMemory("NV ready");

    if (setjmp(gpuInitReturn) != 0) {
        gpuInitActive = false;
        gpuStep = "outside deko3d";
        gpuTrace = false;
        logResult("deko3d initialization", gpuInitError);
        return false;
    }
    gpuInitActive = true;
    const bool ready = initializeGpu(window);
    gpuInitActive = false;
    if (ready && createTexture(atlasMemory_, atlas_, atlasPixels_, AtlasWidth, AtlasHeight,
        AtlasWidth, DkImageFormat_R8_Unorm, 0)) {
        for (unsigned index = 1; index < ImageDescriptors; ++index)
            setImageDescriptor(index, atlas_);
    }
    return ready && atlasPixels_;
}

void Renderer::beginFrame(double seconds) {
    border_ = borderFrame(seconds);
}

DkResult Renderer::allocateDevice(void*, size_t alignment, size_t size, void** memory) {
    *memory = memalign(std::max(alignment, alignof(void*)), size);
    return *memory ? DkResult_Success : DkResult_OutOfMemory;
}

void Renderer::freeDevice(void*, void* memory) {
    std::free(memory);
}

bool Renderer::createQueue() {
    DkQueueMaker maker{};
    dkQueueMakerDefaults(&maker, device_);
    maker.flags = DkQueueFlags_Graphics | DkQueueFlags_DisableZcull;
    queue_ = DK_START(dkQueueCreate, &maker);
    return queue_ != nullptr;
}

bool Renderer::initializeGpu(NWindow* window) {
    DkDeviceMaker deviceMaker{};
    DK_START(dkDeviceMakerDefaults, &deviceMaker);
    deviceMaker.cbDebug = debugCallback;
    deviceMaker.cbAlloc = allocateDevice;
    deviceMaker.cbFree = freeDevice;
    device_ = DK_START(dkDeviceCreate, &deviceMaker);
    nvExit();
    logLine("nvExit released explicit probe reference");
    nvProbe_ = false;
    if (!device_)
        return false;

    if (!createQueue())
        return false;

    commandMemory_ = allocate(CommandBytes * Slots, SharedFlags);
    frameMemory_ = allocate(VertexStride * Slots, VertexFlags);
    descriptors_ = allocate(DK_MEMBLOCK_ALIGNMENT, SharedFlags | DkMemBlockFlags_ZeroFillInit);
    if (!commandMemory_ || !frameMemory_ || !descriptors_ || !createWindowImages(window) || !createShaders())
        return false;

    DkSampler sampler{};
    dkSamplerDefaults(&sampler);
    sampler.minFilter = sampler.magFilter = DkFilter_Linear;
    sampler.wrapMode[0] = sampler.wrapMode[1] = sampler.wrapMode[2] = DkWrapMode_ClampToEdge;
    DkSamplerDescriptor samplerDesc{};
    dkSamplerDescriptorInitialize(&samplerDesc, &sampler);
    std::memcpy(static_cast<unsigned char*>(dkMemBlockGetCpuAddr(descriptors_)) + SamplerOffset,
        &samplerDesc, sizeof(samplerDesc));

    DkCmdBufMaker commandsMaker{};
    DK_START(dkCmdBufMakerDefaults, &commandsMaker, device_);
    commands_ = DK_START(dkCmdBufCreate, &commandsMaker);
    return commands_ != nullptr;
}

bool Renderer::createTexture(DkMemBlock& memory, DkImage& image, unsigned char*& pixels,
    u32 width, u32 height, u32 stride, DkImageFormat format, unsigned descriptor) {
    // Optional allocations have their own recovery boundary. Nothing has been submitted here.
    if (setjmp(gpuInitReturn) != 0) {
        gpuInitActive = false;
        gpuStep = "outside deko3d";
        gpuTrace = false;
        logResult("optional texture disabled", gpuInitError);
        if (memory)
            dkMemBlockDestroy(memory);
        memory = nullptr;
        pixels = nullptr;
        return false;
    }
    gpuInitActive = true;
    DkImageLayoutMaker maker{};
    dkImageLayoutMakerDefaults(&maker, device_);
    maker.flags = DkImageFlags_PitchLinear;
    maker.format = format;
    maker.dimensions[0] = width;
    maker.dimensions[1] = height;
    maker.pitchStride = stride;
    DkImageLayout layout{};
    DK_START(dkImageLayoutInitialize, &layout, &maker);
    const u32 bytes = aligned(dkImageLayoutGetSize(&layout), DK_MEMBLOCK_ALIGNMENT);
    logLine("texture %u: %ux%u pitch=%u layout=%zu align=%u block=%u", descriptor,
        width, height, stride, dkImageLayoutGetSize(&layout), dkImageLayoutGetAlignment(&layout), bytes);
    memory = allocate(bytes, DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_ZeroFillInit);
    if (memory) {
        DK_START(dkImageInitialize, &image, &layout, memory, 0);
        pixels = static_cast<unsigned char*>(dkMemBlockGetCpuAddr(memory));
        setImageDescriptor(descriptor, image);
    }
    gpuInitActive = false;
    return pixels != nullptr;
}

void Renderer::setImageDescriptor(unsigned index, const DkImage& image) {
    DkImageView view{};
    dkImageViewDefaults(&view, &image);
    DkImageDescriptor descriptor{};
    dkImageDescriptorInitialize(&descriptor, &view, false, false);
    std::memcpy(static_cast<unsigned char*>(dkMemBlockGetCpuAddr(descriptors_)) + index * sizeof(descriptor),
        &descriptor, sizeof(descriptor));
}

bool Renderer::enableCover() {
    return createTexture(coverMemory_, cover_, coverPixels_, CoverSize, CoverSize,
        CoverSize * 4, DkImageFormat_RGBA8_Unorm, 1);
}

bool Renderer::enableBackdrop() {
    return createTexture(backdropMemory_, backdrop_, backdropPixels_, BackdropSize, BackdropSize,
        BackdropSize * 4, DkImageFormat_RGBA8_Unorm, 2);
}

bool Renderer::texturesIdle(unsigned regions, bool backdrop) {
    for (auto& slot : slots_) {
        if (slot.busy && ((slot.coverSamples & regions) || (backdrop && slot.samplesBackdrop))) {
            const auto result = dkFenceWait(&slot.done, 0);
            if (result == DkResult_Timeout)
                return false;
            if (result != DkResult_Success) {
                textureError_ = true;
                return false;
            }
            slot.busy = false;
        }
    }
    return true;
}

bool Renderer::prepareBackdrop() {
    return texturesIdle(0, true);
}

void Renderer::writeBackdrop(const unsigned char* pixels) {
    std::memcpy(backdropPixels_, pixels, BackdropBytes);
    backdropDirty_ = true;
}

void Renderer::disableCover() {
    // Only used before the first submission if the worker could not start.
    if (coverMemory_)
        dkMemBlockDestroy(coverMemory_);
    coverMemory_ = nullptr;
    coverPixels_ = nullptr;
    if (atlasMemory_)
        setImageDescriptor(1, atlas_);
}

DkMemBlock Renderer::allocate(u32 size, u32 flags) {
    DkMemBlockMaker maker{};
    DK_START(dkMemBlockMakerDefaults, &maker, device_, size);
    maker.flags = flags;
    logLine("memblock bytes=0x%X flags=0x%X", size, flags);
    return DK_START(dkMemBlockCreate, &maker);
}

bool Renderer::createShaders() {
    const auto sizeOf = [](const unsigned char* begin, const unsigned char* end) {
        return static_cast<u32>(reinterpret_cast<std::uintptr_t>(end) -
            reinterpret_cast<std::uintptr_t>(begin));
    };
    const u32 vertexBytes = sizeOf(stage1_panel_vert, stage1_panel_vert_end);
    const u32 fragmentBytes = sizeOf(stage1_panel_frag, stage1_panel_frag_end);
    const u32 fragmentOffset = aligned(vertexBytes, DK_SHADER_CODE_ALIGNMENT);
    const u32 bytes = aligned(fragmentOffset + fragmentBytes + DK_SHADER_CODE_UNUSABLE_SIZE,
        DK_MEMBLOCK_ALIGNMENT);
    shaderMemory_ = allocate(bytes, SharedFlags | DkMemBlockFlags_Code);
    if (!shaderMemory_)
        return false;

    auto* memory = static_cast<unsigned char*>(DK_START(dkMemBlockGetCpuAddr, shaderMemory_));
    if (!memory)
        return false;
    std::memcpy(memory, stage1_panel_vert, vertexBytes);
    std::memcpy(memory + fragmentOffset, stage1_panel_frag, fragmentBytes);
    DkShaderMaker maker{};
    logLine("vertex DKSH bytes=0x%X offset=0", vertexBytes);
    DK_START(dkShaderMakerDefaults, &maker, shaderMemory_, 0);
    DK_START(dkShaderInitialize, &shaders_[0], &maker);
    if (!DK_START(dkShaderIsValid, &shaders_[0]) || DK_START(dkShaderGetStage, &shaders_[0]) != DkStage_Vertex)
        return false;
    logLine("fragment DKSH bytes=0x%X offset=0x%X", fragmentBytes, fragmentOffset);
    DK_START(dkShaderMakerDefaults, &maker, shaderMemory_, fragmentOffset);
    DK_START(dkShaderInitialize, &shaders_[1], &maker);
    return DK_START(dkShaderIsValid, &shaders_[1]) && DK_START(dkShaderGetStage, &shaders_[1]) == DkStage_Fragment;
}

bool Renderer::createWindowImages(NWindow* window) {
    DkImageLayoutMaker layoutMaker{};
    DK_START(dkImageLayoutMakerDefaults, &layoutMaker, device_);
    layoutMaker.flags = DkImageFlags_UsageRender | DkImageFlags_UsagePresent;
    layoutMaker.format = DkImageFormat_RGBA8_Unorm;
    layoutMaker.dimensions[0] = PanelWidth;
    layoutMaker.dimensions[1] = PanelHeight;
    DkImageLayout layout{};
    logLine("image layout type=%u format=0x%X flags=0x%X dimensions=%ux%u slots=%u",
        static_cast<u32>(layoutMaker.type), static_cast<u32>(layoutMaker.format),
        layoutMaker.flags, layoutMaker.dimensions[0], layoutMaker.dimensions[1], Slots);
    DK_START(dkImageLayoutInitialize, &layout, &layoutMaker);

    const auto imageBytes = static_cast<u32>(DK_START(dkImageLayoutGetSize, &layout));
    const auto alignment = DK_START(dkImageLayoutGetAlignment, &layout);
    const u32 stride = aligned(imageBytes, alignment);
    const u32 blockBytes = aligned(stride * Slots, DK_MEMBLOCK_ALIGNMENT);
    imagesMemory_ = allocate(blockBytes, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
    if (!imagesMemory_)
        return false;

    const DkImage* images[Slots];
    for (u32 i = 0; i < Slots; ++i) {
        logLine("image slot=%u offset=0x%X", i, i * stride);
        DK_START(dkImageInitialize, &images_[i], &layout, imagesMemory_, i * stride);
        images[i] = &images_[i];
    }
    DkSwapchainMaker maker{};
    const bool validWindow = nwindowIsValid(window);
    logLine("nwindowIsValid before swapchain=%s", validWindow ? "true" : "false");
    if (!validWindow)
        return false;
    DK_START(dkSwapchainMakerDefaults, &maker, device_, window, images, Slots);
    swapchain_ = DK_START(dkSwapchainCreate, &maker);
    if (!swapchain_)
        return false;
    DK_START(dkSwapchainSetSwapInterval, swapchain_, 1);
    logLine("swapchain bytes per image=%u alignment=%u stride=%u total=%u",
        imageBytes, alignment, stride, blockBytes);
    return true;
}

bool Renderer::wait(Slot& slot) {
    if (!slot.busy)
        return true;
    const DkResult result = dkFenceWait(&slot.done, 250'000'000);
    if (result != DkResult_Success) {
        logLine("frame completion DkResult=0x%08X", static_cast<u32>(result));
        return false;
    }
    slot.busy = false;
    return true;
}

Quad* Renderer::acquire() {
    if (!queue_ || dkQueueIsInErrorState(queue_))
        return nullptr;
    const bool trace = firstFrame_;
    acquired_ = DK_FRAME(dkQueueAcquireImage, queue_, swapchain_);
    if (acquired_ < 0 || acquired_ >= static_cast<int>(Slots) || !wait(slots_[acquired_]))
        return nullptr;
    auto* vertices = static_cast<unsigned char*>(dkMemBlockGetCpuAddr(frameMemory_));
    return reinterpret_cast<Quad*>(vertices + vertexOffset(acquired_));
}

bool Renderer::prepareAtlas() {
    if (textureError_)
        return false;
    if (!atlasDirty_) {
        for (auto& slot : slots_) {
            if (!wait(slot)) {
                textureError_ = true;
                return false;
            }
        }
        atlasDirty_ = true;
    }
    return true;
}

bool Renderer::prepareCover(CoverRegion region) {
    return texturesIdle(coverMask(region), false);
}

bool Renderer::present(const Canvas& canvas) {
    if (textureError_ || acquired_ < 0)
        return false;

    const bool trace = firstFrame_;
    Slot& slot = slots_[acquired_];
    const u32 vertices = canvas.size() * sizeof(Quad);
    if (!vertices || dkMemBlockFlushCpuCache(frameMemory_, vertexOffset(acquired_), vertices) != DkResult_Success)
        return false;
    if (atlasDirty_ && dkMemBlockFlushCpuCache(atlasMemory_, 0, AtlasWidth * AtlasHeight) != DkResult_Success)
        return false;
    if (backdropDirty_ && dkMemBlockFlushCpuCache(backdropMemory_, 0, BackdropBytes) != DkResult_Success)
        return false;

    DK_FRAME(dkCmdBufClear, commands_);
    DK_FRAME(dkCmdBufAddMemory, commands_, commandMemory_, commandOffset(acquired_), CommandBytes);
    const auto& appearance = border_;
    const unsigned appearanceOffset = AppearanceOffset + acquired_ * DK_UNIFORM_BUF_ALIGNMENT;
    static_assert(SamplerOffset + sizeof(DkSamplerDescriptor) <= AppearanceOffset);
    std::memcpy(static_cast<unsigned char*>(dkMemBlockGetCpuAddr(descriptors_)) + appearanceOffset,
        &appearance, sizeof(appearance));
    u32 invalidate = DkInvalidateFlags_Descriptors | DkInvalidateFlags_Shader;
    if (atlasDirty_ || coverDirty_ || backdropDirty_)
        invalidate |= DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache;
    DK_FRAME(dkCmdBufBarrier, commands_, DkBarrier_None, invalidate);

    DkImageView target{};
    dkImageViewDefaults(&target, &images_[acquired_]);
    const DkImageView* targets[]{&target};
    DK_FRAME(dkCmdBufBindRenderTargets, commands_, targets, 1, nullptr);
    const DkViewport viewport{0, 0, PanelWidth, PanelHeight, 0, 1};
    const DkScissor scissor{0, 0, PanelWidth, PanelHeight};
    dkCmdBufSetViewports(commands_, 0, &viewport, 1);
    dkCmdBufSetScissors(commands_, 0, &scissor, 1);

    DkRasterizerState raster{};
    dkRasterizerStateDefaults(&raster);
    raster.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(commands_, &raster);
    DkDepthStencilState depth{};
    dkDepthStencilStateDefaults(&depth);
    depth.depthTestEnable = false;
    depth.depthWriteEnable = false;
    dkCmdBufBindDepthStencilState(commands_, &depth);
    DkColorState colors{};
    dkColorStateDefaults(&colors);
    dkColorStateSetBlendEnable(&colors, 0, true);
    dkCmdBufBindColorState(commands_, &colors);
    DkColorWriteState channels{};
    dkColorWriteStateDefaults(&channels);
    dkCmdBufBindColorWriteState(commands_, &channels);
    DkBlendState blend{};
    dkBlendStateDefaults(&blend);
    // Every fragment, including cover texels, is premultiplied for source-over.
    blend.srcColorBlendFactor = blend.srcAlphaBlendFactor = DkBlendFactor_One;
    blend.dstColorBlendFactor = blend.dstAlphaBlendFactor = DkBlendFactor_InvSrcAlpha;
    dkCmdBufBindBlendStates(commands_, 0, &blend, 1);

    DK_FRAME(dkCmdBufClearColorFloat, commands_, 0, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 0.0f);
    const DkShader* shaders[]{&shaders_[0], &shaders_[1]};
    DK_FRAME(dkCmdBufBindShaders, commands_, DkStageFlag_GraphicsMask, shaders, 2);
    const DkGpuAddr descriptors = dkMemBlockGetGpuAddr(descriptors_);
    dkCmdBufBindImageDescriptorSet(commands_, descriptors, ImageDescriptors);
    dkCmdBufBindSamplerDescriptorSet(commands_, descriptors + SamplerOffset, 1);
    dkCmdBufBindUniformBuffer(commands_, DkStage_Fragment, 1, descriptors + appearanceOffset, DK_UNIFORM_BUF_ALIGNMENT);
    const DkResHandle handles[]{dkMakeTextureHandle(0, 0), dkMakeTextureHandle(1, 0),
        dkMakeTextureHandle(2, 0)};
    dkCmdBufBindTextures(commands_, DkStage_Fragment, 0, handles, std::size(handles));

    constexpr DkVtxAttribState attributes[] = {
        {.bufferId=0, .isFixed=0, .offset=offsetof(Quad, rect),  .size=DkVtxAttribSize_4x32, .type=DkVtxAttribType_Float, .isBgra=0},
        {.bufferId=0, .isFixed=0, .offset=offsetof(Quad, data),  .size=DkVtxAttribSize_4x32, .type=DkVtxAttribType_Float, .isBgra=0},
        {.bufferId=0, .isFixed=0, .offset=offsetof(Quad, style), .size=DkVtxAttribSize_4x32, .type=DkVtxAttribType_Float, .isBgra=0},
        {.bufferId=0, .isFixed=0, .offset=offsetof(Quad, low),   .size=DkVtxAttribSize_4x8,  .type=DkVtxAttribType_Unorm, .isBgra=0},
        {.bufferId=0, .isFixed=0, .offset=offsetof(Quad, high),  .size=DkVtxAttribSize_4x8,  .type=DkVtxAttribType_Unorm, .isBgra=0},
    };
    constexpr DkVtxBufferState instances{sizeof(Quad), 1};
    dkCmdBufBindVtxAttribState(commands_, attributes, std::size(attributes));
    dkCmdBufBindVtxBufferState(commands_, &instances, 1);
    dkCmdBufBindVtxBuffer(commands_, 0, dkMemBlockGetGpuAddr(frameMemory_) + vertexOffset(acquired_), vertices);
    DK_FRAME(dkCmdBufDraw, commands_, DkPrimitive_TriangleStrip, 4, canvas.size(), 0, 0);
    dkCmdBufSignalFence(commands_, &slot.done, true);
    const auto commands = DK_FRAME(dkCmdBufFinishList, commands_);
    // Order uncached CPU writes of descriptors, shader code and command memory before the kick.
    __asm__ __volatile__("dmb st" ::: "memory");
    if (!commands)
        return false;
    DK_FRAME(dkQueueSubmitCommands, queue_, commands);
    if (dkQueueIsInErrorState(queue_))
        return false;
    slot.busy = true;
    slot.coverSamples = canvas.coverSamples;
    slot.samplesBackdrop = canvas.usesBackdrop;
    DK_FRAME(dkQueuePresentImage, queue_, swapchain_, acquired_);
    acquired_ = -1;
    atlasDirty_ = coverDirty_ = backdropDirty_ = firstFrame_ = false;
    return !dkQueueIsInErrorState(queue_);
}

Renderer::~Renderer() {
    if (queue_) {
        if (!dkQueueIsInErrorState(queue_))
            dkQueueWaitIdle(queue_);
        DK_START(dkQueueDestroy, queue_);
        queue_ = nullptr;
    }
    if (commands_)
        DK_START(dkCmdBufDestroy, commands_);
    if (swapchain_)
        DK_START(dkSwapchainDestroy, swapchain_);
    if (imagesMemory_)
        DK_START(dkMemBlockDestroy, imagesMemory_);
    if (shaderMemory_)
        DK_START(dkMemBlockDestroy, shaderMemory_);
    if (frameMemory_)
        DK_START(dkMemBlockDestroy, frameMemory_);
    if (commandMemory_)
        DK_START(dkMemBlockDestroy, commandMemory_);
    if (descriptors_)
        DK_START(dkMemBlockDestroy, descriptors_);
    if (atlasMemory_)
        DK_START(dkMemBlockDestroy, atlasMemory_);
    if (coverMemory_)
        DK_START(dkMemBlockDestroy, coverMemory_);
    if (backdropMemory_)
        DK_START(dkMemBlockDestroy, backdropMemory_);
    if (device_)
        DK_START(dkDeviceDestroy, device_);
    if (nvProbe_) {
        nvExit();
        logLine("nvExit released explicit probe reference after failed initialization");
    }
}

} // namespace stage1
