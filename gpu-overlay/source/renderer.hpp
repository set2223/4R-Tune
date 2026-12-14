#pragma once

#include <deko3d.h>
#include <switch.h>
#include "frame.hpp"
#include "appearance.hpp"

namespace stage1 {

class Renderer {
public:
    ~Renderer();
    bool initialize(NWindow* window);
    Quad* acquire();
    bool present(const Canvas& canvas);
    void beginFrame(double seconds);
    bool prepareAtlas();
    bool prepareCover(CoverRegion region);
    bool enableCover();
    void disableCover();
    bool enableBackdrop();
    bool prepareBackdrop();
    void writeBackdrop(const unsigned char* pixels);
    bool backdropReady() const { return backdropPixels_ != nullptr; }
    unsigned char* atlasPixels() const { return atlasPixels_; }
    unsigned char* coverPixels() const { return coverPixels_; }
    void coverWritten() { coverDirty_ = true; }

private:
    static constexpr u32 Slots = 2;
    static constexpr u32 UiImages = 3;
    static constexpr u32 ImageDescriptors = UiImages;
    static constexpr u32 SamplerOffset = ImageDescriptors * sizeof(DkImageDescriptor);
    static constexpr u32 AppearanceOffset = DK_MEMBLOCK_ALIGNMENT - Slots * DK_UNIFORM_BUF_ALIGNMENT;
    struct Slot {
        DkFence done{};
        bool busy = false;
        unsigned coverSamples = 0;
        bool samplesBackdrop = false;
    };

    bool initializeGpu(NWindow* window);
    bool createQueue();
    static DkResult allocateDevice(void* user, size_t alignment, size_t size, void** memory);
    static void freeDevice(void* user, void* memory);
    DkMemBlock allocate(u32 size, u32 flags);
    bool createWindowImages(NWindow* window);
    bool createShaders();
    bool createTexture(DkMemBlock& memory, DkImage& image, unsigned char*& pixels,
        u32 width, u32 height, u32 stride, DkImageFormat format, unsigned descriptor);
    void setImageDescriptor(unsigned index, const DkImage& image);
    bool wait(Slot& slot);
    bool texturesIdle(unsigned regions, bool backdrop);

    DkDevice device_{};
    DkQueue queue_{};
    DkCmdBuf commands_{};
    DkMemBlock imagesMemory_{};
    DkMemBlock shaderMemory_{};
    DkMemBlock frameMemory_{};
    DkMemBlock commandMemory_{};
    DkMemBlock descriptors_{};
    DkMemBlock atlasMemory_{};
    DkMemBlock coverMemory_{};
    DkMemBlock backdropMemory_{};
    DkImage atlas_{};
    DkImage cover_{};
    DkImage backdrop_{};
    unsigned char* atlasPixels_ = nullptr;
    unsigned char* coverPixels_ = nullptr;
    unsigned char* backdropPixels_ = nullptr;
    DkSwapchain swapchain_{};
    DkImage images_[Slots]{};
    DkShader shaders_[2]{};
    Slot slots_[Slots]{};
    int acquired_ = -1;
    bool firstFrame_ = true;
    bool atlasDirty_ = false;
    bool coverDirty_ = false;
    bool backdropDirty_ = false;
    bool textureError_ = false;
    bool nvProbe_ = false;
    BorderFrame border_{};
};

} // namespace stage1

