//
// Created by Stefan Balta on 2026-07-12.
//

#ifndef PIXELKILN_PIXELKILN_H
#define PIXELKILN_PIXELKILN_H

#include <cstdint>
#include <functional>
#include <memory>

#include "computeProgram.h"
#include "config.h"
#include "imageDesc.h"
#include "nativeWindow.h"
#include "programCall.h"
#include "rasterDrawProgram.h"
#include "reflectedProgram.h"
#include "swapchainDesc.h"

class PixelKilnImpl;

// Not thread-safe. Handles are uint64_t and 0 is never a valid handle.
// Resources created by the user are owned by the user; destroying one that the GPU is still using is safe,
// destruction is deferred until the GPU is done with it.
class PixelKiln
{
private:
    std::unique_ptr<PixelKilnImpl> m_impl;
public:
    // debugName, where offered below, is an optional label for the created object visible in graphics debuggers
    // (RenderDoc, Nsight) via VK_EXT_debug_utils; ignored (no cost) if the extension isn't available.
    uint64_t loadComputeProgram(const ComputeProgram &program, const char* debugName = nullptr);
    uint64_t loadRasterDrawProgram(const RasterDrawProgram &program, const char* debugName = nullptr);
    void unloadProgram(uint64_t program);
    // Loads the program of reflected shaders (pixelkiln_add_shaders(... REFLECT ...), see shaderReflection.h): a
    // compute shader like kilnShaders::scaleComp, or kilnShaders::RasterDrawShaders<Vertex, Fragment>. The program is
    // Shaders::program(), changed by configure first if given: a raster program needs what its shaders don't say, at
    // least its colorFormats or depthFormat. debugName defaults to the shaders' file names. The returned program makes
    // its calls (see ReflectedProgram):
    //   auto scale = kiln.loadProgram<kilnShaders::scaleComp>();
    //   auto draw = kiln.loadProgram<Shaders>([](RasterDrawProgram &program) { program.colorFormats = {format}; });
    //   ProgramCall call = scale.callCovering(count);
    template <typename Shaders>
    ReflectedProgram<Shaders> loadProgram(
        const std::function<void(typename ReflectedProgram<Shaders>::Description &)> &configure = {},
        const char* debugName = Shaders::name);
    template <typename Shaders>
    void unloadProgram(const ReflectedProgram<Shaders> &program)
    {
        unloadProgram(program.handle);
    }

    // Buffers can be used as vertex, index, storage and indirect buffers.
    uint64_t createBuffer(uint64_t size, const char* debugName = nullptr);
    void destroyBuffer(uint64_t buffer);
    // Copies data into staging before returning. The GPU copy is recorded for the transfer queue and runs
    // asynchronously once submitted, normally by the next flush() (see flush). Staging is a 16 MiB ring shared by the
    // recorded and unfinished uploads, uploads over 4 MiB go through it in 4 MiB pieces. When it is full, the upload
    // waits for the oldest staged uploads to be copied, submitting the recorded ones first if they are among them.
    void uploadBuffer(uint64_t buffer, const void* data, uint64_t size, uint64_t offset = 0);
    // Blocks until every earlier GPU use of the buffer is done and the data is in `data`. Submits and waits for all
    // recorded uploads, and all recorded calls if one of them uses the buffer.
    void downloadBuffer(uint64_t buffer, void* data, uint64_t size, uint64_t offset = 0);

    uint64_t createImage(const ImageDesc &desc, const char* debugName = nullptr);
    void destroyImage(uint64_t image);
    // The sample counts a render target of this format supports, as a bitmask of the counts themselves: 4x MSAA works
    // when getSupportedSampleCounts(format) & 4. 0 when the format can't be rendered to at all.
    uint32_t getSupportedSampleCounts(ImageFormat format);
    // Whole image, tightly packed rows. Depth images can't be uploaded or downloaded. Uploads are recorded and
    // downloads block like their buffer counterparts. Images up to 4 MiB are staged in the upload ring, larger ones in
    // a buffer of their own, freed once the copy is done (see flush).
    void uploadImage(uint64_t image, const void* data, uint64_t size);
    void downloadImage(uint64_t image, void* data, uint64_t size);

    // Copies the call's uniform data and push constants and records the program for the all queue, without submitting
    // it: recorded calls and uploads build up until flush(). Returns the call's ticket for isComplete/wait. Uniform
    // data goes into a 4 MiB ring shared with submitted calls that haven't finished, each binding rounded up to the
    // device's minUniformBufferOffsetAlignment (up to 256 bytes). When it is full, record() waits for the oldest calls
    // in it; if they are still recorded, it submits everything recorded and waits for all of it (the GPU had nothing
    // to run while it was recorded). flush() before the recorded uniform data adds up to 4 MiB to avoid that.
    // A raster call whose pipeline state (the DrawState fields marked (pipeline)) differs from every combination its
    // program has drawn with first compiles a pipeline for it, which can take milliseconds; later calls reuse it until
    // the program is unloaded. If compiling fails (out of memory), record() throws and nothing is recorded.
    uint64_t record(const ProgramCall &call);
    // Submits everything recorded and not submitted yet: the uploads as one transfer queue submission, then the calls
    // as one all queue submission, which waits for all of the uploads if any call uses an uploaded resource. Recorded
    // work also goes to the GPU without waiting for flush() when something needs it, a batch always as a whole:
    //  - wait/isComplete on a recorded call's ticket, waitIdle, present: everything
    //  - a download: the recorded uploads, and the recorded calls too if one uses the downloaded resource
    //  - an upload into a resource a recorded call uses: everything, the call has to see the old contents
    //  - acquireSwapchainImage when it recreates the swapchain, and destroySwapchain: the recorded calls (after the
    //    recorded uploads), and they wait for all submitted work
    //  - a uniform ring full of recorded calls (see record): everything, and record() waits for it
    //  - an upload ring full of recorded uploads (see uploadBuffer): the recorded uploads, and the upload waits for
    //    them
    //  - recorded image uploads over 4 MiB (staged in buffers of their own) adding up to 16 MiB: the recorded uploads
    // If a submission fails (e.g. out of memory), the function that triggered it throws and the work in it is lost:
    // upload lost uploads again (their resources' contents are undefined), lost calls never run. When only the uploads'
    // submission failed, the recorded calls stay recorded and go with the next submission, on those contents.
    void flush();
    // record() followed by flush(). Returns without waiting for the GPU (unless record() has to, see record), the
    // returned ticket can be passed to isComplete/wait.
    uint64_t call(const ProgramCall &call);
    bool isComplete(uint64_t ticket);
    void wait(uint64_t ticket);
    void waitIdle();

    // Presents into an application-owned window. Each frame: acquireSwapchainImage, record() the calls rendering to the
    // returned image, present. The image handle is only valid until present(). present() flushes (the recorded uploads
    // first): the recorded calls go to the GPU as one submission, which waits for the window to release the image.
    // flush() before recording the first call using it lets the earlier ones start right away.
    uint64_t createSwapchain(const NativeWindow &window, const SwapchainDesc &desc);
    void destroySwapchain(uint64_t swapchain); // before the window is destroyed
    void resizeSwapchain(uint64_t swapchain, uint32_t width, uint32_t height); // applied at the next acquire
    SwapchainInfo getSwapchainInfo(uint64_t swapchain);
    // Returns 0 when there is nothing to render to (e.g. the window is minimized). It may sleep (see
    // SwapchainDesc::maxFramesInFlight) while work recorded before it waits: flush() first to let that work run.
    uint64_t acquireSwapchainImage(uint64_t swapchain);
    void present(uint64_t swapchain);

    PixelKiln();
    PixelKiln(Config config);
    ~PixelKiln();
};

template <typename Shaders>
ReflectedProgram<Shaders> PixelKiln::loadProgram(
    const std::function<void(typename ReflectedProgram<Shaders>::Description &)> &configure, const char* debugName)
{
    ReflectedProgram<Shaders> program;
    if constexpr (kilnShaders::detail::IsProgramShaders<Shaders>::value) { // else ReflectedProgram reports Shaders
        typename ReflectedProgram<Shaders>::Description description = Shaders::program();
        if (configure) {
            configure(description);
        }
        if constexpr (ReflectedProgram<Shaders>::isCompute) {
            program.handle = loadComputeProgram(description, debugName);
        } else {
            program.handle = loadRasterDrawProgram(description, debugName);
            program.colorTargetCount = uint32_t(description.colorFormats.size());
            program.vertexBufferCount = uint32_t(description.vertexLayout.buffers.size());
        }
    }
    return program;
}


#endif //PIXELKILN_PIXELKILN_H
