//
// Created by Stefan Balta on 2026-09-26.
//

// record() / flush() and deferred uploads: calls and uploads build up in two open batches (transfer and all queue) and
// go to the GPU with flush(), or earlier when something needs them (wait, isComplete, a download, an upload into a
// resource a recorded call uses, a full staging ring, waitIdle). Whatever gets submitted when, the results must be as if
// every operation ran in the order it was issued.

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "testFramework.h"
#include "testUtil.h"

static const uint32_t scaleSpirv[] =
#include "scale.comp.h"
;
static const uint32_t storeSpirv[] =
#include "store.comp.h"
;
static const uint32_t doubleSpirv[] =
#include "double.comp.h"
;
static const uint32_t readbackSpirv[] =
#include "readback.comp.h"
;
static const uint32_t positionVertSpirv[] =
#include "position.vert.h"
;
static const uint32_t solidFragSpirv[] =
#include "solid.frag.h"
;
static const uint32_t gradientSpirv[] =
#include "gradient.comp.h"
;
static const uint32_t pushConstantSpirv[] =
#include "pushConstant.comp.h"
;

// scale.comp: output[i] = input[i] * scale + bias for i < count.
struct ScaleParams {
    float scale;
    float bias;
    uint32_t count;
};

static uint64_t loadScale(PixelKiln &kiln)
{
    return kiln.loadComputeProgram({shaderFrom(scaleSpirv), {UNIFORM_BINDING_TYPE_BUFFER,
                                                              UNIFORM_BINDING_TYPE_STORAGE_BUFFER,
                                                              UNIFORM_BINDING_TYPE_STORAGE_BUFFER}});
}

// `params` is only read by record()/call(), it may be a temporary of the calling expression.
static ProgramCall scaleCall(uint64_t program, const ScaleParams &params, uint64_t input, uint64_t output)
{
    ProgramCall call{};
    call.type = PROGRAM_TYPE_COMPUTE;
    call.program = program;
    call.bindings = {{.data = &params, .size = sizeof(params)}, {.resource = input}, {.resource = output}};
    call.groupCountX = (params.count + 63) / 64;
    return call;
}

static uint64_t loadStore(PixelKiln &kiln)
{
    return kiln.loadComputeProgram({shaderFrom(storeSpirv),
                                    {UNIFORM_BINDING_TYPE_BUFFER, UNIFORM_BINDING_TYPE_STORAGE_BUFFER}});
}

// store.comp: output[params[0]] = params[1].
static ProgramCall storeCall(uint64_t program, const uint32_t (&params)[2], uint64_t output)
{
    ProgramCall call{};
    call.type = PROGRAM_TYPE_COMPUTE;
    call.program = program;
    call.bindings = {{.data = params, .size = sizeof(params)}, {.resource = output}};
    return call;
}

static uint64_t loadDouble(PixelKiln &kiln)
{
    return kiln.loadComputeProgram({shaderFrom(doubleSpirv), {UNIFORM_BINDING_TYPE_STORAGE_BUFFER,
                                                               UNIFORM_BINDING_TYPE_STORAGE_BUFFER}});
}

// double.comp: destination[i] = source[i] * 2 + 1 for the first count (multiple of 64) values.
static ProgramCall doubleCall(uint64_t program, uint64_t source, uint64_t destination, uint32_t count)
{
    ProgramCall call{};
    call.type = PROGRAM_TYPE_COMPUTE;
    call.program = program;
    call.bindings = {{.resource = source}, {.resource = destination}};
    call.groupCountX = count / 64;
    return call;
}

static uint64_t loadReadback(PixelKiln &kiln)
{
    return kiln.loadComputeProgram({shaderFrom(readbackSpirv), {UNIFORM_BINDING_TYPE_SAMPLER,
                                                                UNIFORM_BINDING_TYPE_STORAGE_BUFFER,
                                                                UNIFORM_BINDING_TYPE_BUFFER}});
}

// readback.comp: copies a width x height (multiples of 8) sampled RGBA8 image into a buffer of packed texels.
static ProgramCall readbackCall(uint64_t program, uint64_t image, uint64_t output, const uint32_t &width,
                                uint32_t height)
{
    ProgramCall call{};
    call.type = PROGRAM_TYPE_COMPUTE;
    call.program = program;
    call.bindings = {{.resource = image, .sampler = {SAMPLER_FILTER_NEAREST}}, {.resource = output},
                     {.data = &width, .size = sizeof(width)}};
    call.groupCountX = width / 8;
    call.groupCountY = height / 8;
    return call;
}

// position.vert + solid.frag into one RGBA8 target.
static uint64_t loadSolidDraw(PixelKiln &kiln)
{
    RasterDrawProgram program{};
    program.vertexShader = shaderFrom(positionVertSpirv);
    program.fragmentShader = shaderFrom(solidFragSpirv);
    program.uniformBindings = {UNIFORM_BINDING_TYPE_BUFFER};
    program.vertexLayout.buffers = {{4 * sizeof(float)}};
    program.vertexLayout.attributes = {{0, 0, VERTEX_FORMAT_FLOAT4, 0}};
    program.colorFormats = {IMAGE_FORMAT_RGBA8_UNORM};
    return kiln.loadRasterDrawProgram(program);
}

static ProgramCall solidDrawCall(uint64_t program, uint64_t target, uint64_t vertices, const float (&color)[4])
{
    ProgramCall call{};
    call.type = PROGRAM_TYPE_RASTER_DRAW;
    call.program = program;
    call.bindings = {{.data = color, .size = sizeof(color)}};
    call.colorTargets = {{target, true, {0.0f, 0.0f, 0.0f, 1.0f}}};
    call.vertexBuffers = {vertices};
    call.vertexCount = 3;
    return call;
}

static const float FULL_SCREEN_TRIANGLE[12] = {-1.0f, -1.0f, 0.0f, 1.0f, 3.0f, -1.0f, 0.0f, 1.0f,
                                               -1.0f, 3.0f, 0.0f, 1.0f};

// gradient.comp: storage image pixel (x, y) = (x, y, 0, 255), binding 0 is EMPTY.
static uint64_t loadGradient(PixelKiln &kiln)
{
    return kiln.loadComputeProgram({shaderFrom(gradientSpirv),
                                    {UNIFORM_BINDING_TYPE_EMPTY, UNIFORM_BINDING_TYPE_STORAGE_IMAGE}});
}

static ProgramCall gradientCall(uint64_t program, uint64_t image, uint32_t width, uint32_t height)
{
    ProgramCall call{};
    call.type = PROGRAM_TYPE_COMPUTE;
    call.program = program;
    call.bindings = {{}, {.resource = image}};
    call.groupCountX = width / 8;
    call.groupCountY = height / 8;
    return call;
}

static uint32_t gradientTexel(uint32_t x, uint32_t y)
{
    return packRgba(x, y, 0, 255);
}

template <typename T>
static int countMismatches(const std::vector<T> &actual, const std::vector<T> &expected)
{
    int wrong = 0;
    for (size_t i = 0; i < actual.size() && i < expected.size(); i++) {
        wrong += !(actual[i] == expected[i]);
    }
    return wrong + int(actual.size() > expected.size() ? actual.size() - expected.size()
                                                       : expected.size() - actual.size());
}

// ---------------------------------------------------------------------------------------------------------------------
// 1. Dependent chains of recorded calls

// A three buffer chain a -> b -> c -> a -> ... recorded without submitting, then one flush. Each step reads what the
// previous one wrote and overwrites what an earlier one read, all within one submission (and the upload of `a` is
// deferred too, in the transfer submission the calls wait for).
TEST(record_chain_single_flush)
{
    PixelKiln kiln;
    uint64_t program = loadScale(kiln);
    const uint32_t count = 4096;
    uint64_t buffers[3] = {kiln.createBuffer(count * sizeof(float)), kiln.createBuffer(count * sizeof(float)),
                           kiln.createBuffer(count * sizeof(float))};
    std::vector<float> model(count);
    for (uint32_t i = 0; i < count; i++) {
        model[i] = float(i % 97);
    }
    kiln.uploadBuffer(buffers[0], model.data(), count * sizeof(float));

    const int steps = 60;
    uint64_t previous = 0;
    for (int step = 0; step < steps; step++) {
        // Exact float arithmetic: small integers, scales of +-1 and 2 only while values stay small.
        const float scale = step % 3 == 0 ? -1.0f : (step % 7 == 0 ? 2.0f : 1.0f);
        const float bias = float(step % 11) - 5.0f;
        uint64_t ticket = kiln.record(scaleCall(program, {scale, bias, count}, buffers[step % 3],
                                                buffers[(step + 1) % 3]));
        CHECK(ticket > previous);
        previous = ticket;
        for (float &value : model) {
            value = value * scale + bias;
        }
    }
    kiln.flush();
    std::vector<float> result = download<float>(kiln, buffers[steps % 3], count);
    CHECK_EQ(countMismatches(result, model), 0);
    CHECK(kiln.isComplete(previous));
}

// wait() on a ticket that was recorded but never flushed has to submit it (and the deferred upload it reads).
TEST(record_wait_on_unflushed_ticket)
{
    PixelKiln kiln;
    uint64_t program = loadDouble(kiln);
    const uint32_t count = 64 * 64;
    uint64_t a = kiln.createBuffer(count * sizeof(uint32_t));
    uint64_t b = kiln.createBuffer(count * sizeof(uint32_t));
    std::vector<uint32_t> model(count);
    for (uint32_t i = 0; i < count; i++) {
        model[i] = i;
    }
    kiln.uploadBuffer(a, model.data(), count * sizeof(uint32_t));
    std::vector<uint64_t> tickets;
    for (int i = 0; i < 10; i++) {
        tickets.push_back(kiln.record(doubleCall(program, i % 2 ? b : a, i % 2 ? a : b, count)));
        for (uint32_t &value : model) {
            value = value * 2 + 1;
        }
    }
    kiln.wait(tickets[4]);
    for (int i = 0; i <= 4; i++) {
        CHECK(kiln.isComplete(tickets[i]));
    }
    // More recorded after the wait submitted the first ones: a second batch, again only submitted by a wait.
    for (int i = 10; i < 16; i++) {
        tickets.push_back(kiln.record(doubleCall(program, i % 2 ? b : a, i % 2 ? a : b, count)));
        for (uint32_t &value : model) {
            value = value * 2 + 1;
        }
    }
    kiln.wait(tickets.back());
    for (uint64_t ticket : tickets) {
        CHECK(kiln.isComplete(ticket));
    }
    // 16 steps from a: the last one wrote a.
    CHECK_EQ(countMismatches(download<uint32_t>(kiln, a, count), model), 0);
}

// Polling isComplete alone (no flush, no wait, no download) must get recorded calls submitted and completed.
TEST(record_poll_is_complete)
{
    PixelKiln kiln;
    uint64_t program = loadStore(kiln);
    const uint32_t slots = 32;
    uint64_t output = kiln.createBuffer(slots * sizeof(uint32_t));
    std::vector<uint32_t> zeros(slots, 0);
    kiln.uploadBuffer(output, zeros.data(), slots * sizeof(uint32_t));
    auto poll = [&](uint64_t ticket) {
        const auto start = std::chrono::steady_clock::now();
        while (!kiln.isComplete(ticket)) {
            REQUIRE(std::chrono::steady_clock::now() - start < std::chrono::seconds(30));
        }
    };

    uint64_t first = 0;
    uint64_t last = 0;
    for (uint32_t i = 0; i < 200; i++) {
        const uint32_t params[2] = {i % slots, i};
        last = kiln.record(storeCall(program, params, output));
        if (i == 0) {
            first = last;
        }
    }
    poll(last);
    CHECK(kiln.isComplete(first));

    // Polling the first ticket of a recorded run submits the whole run.
    uint64_t runFirst = 0;
    for (uint32_t i = 200; i < 300; i++) {
        const uint32_t params[2] = {i % slots, i};
        last = kiln.record(storeCall(program, params, output));
        if (i == 200) {
            runFirst = last;
        }
    }
    poll(runFirst);
    poll(last);

    // call() is record() + flush(): it submits the calls recorded before it too.
    const uint32_t recorded[2] = {0, 1000};
    uint64_t recordedTicket = kiln.record(storeCall(program, recorded, output));
    const uint32_t called[2] = {1, 1001};
    uint64_t calledTicket = kiln.call(storeCall(program, called, output));
    CHECK(calledTicket > recordedTicket);
    poll(calledTicket);
    CHECK(kiln.isComplete(recordedTicket));

    std::vector<uint32_t> expected(slots);
    for (uint32_t k = 0; k < slots; k++) {
        expected[k] = k + slots * ((299 - k) / slots);
    }
    expected[0] = 1000;
    expected[1] = 1001;
    CHECK_EQ(countMismatches(download<uint32_t>(kiln, output, slots), expected), 0);
}

// ---------------------------------------------------------------------------------------------------------------------
// 2. Write after read / write after write across the two batches

// upload A; record(read A); upload A again; record(read A); flush. The second upload must not land before the first call
// read A, although the calls and the uploads are in two batches that are only submitted later.
TEST(record_upload_war_buffer)
{
    PixelKiln kiln;
    uint64_t program = loadScale(kiln);
    const uint32_t count = 2048;
    const int rounds = 8;
    uint64_t input = kiln.createBuffer(count * sizeof(float));
    std::vector<uint64_t> outputs;
    for (int r = 0; r < rounds; r++) {
        outputs.push_back(kiln.createBuffer(count * sizeof(float)));
    }
    auto data = [&](int round) {
        std::vector<float> values(count);
        for (uint32_t i = 0; i < count; i++) {
            values[i] = float((uint32_t(round) * 131 + i) % 1000);
        }
        return values;
    };

    for (int r = 0; r < rounds; r++) {
        std::vector<float> values = data(r);
        if (r % 2 == 0) {
            kiln.uploadBuffer(input, values.data(), count * sizeof(float));
        } else {
            // Half the rounds rewrite only the second half: the first half keeps the previous round's data.
            kiln.uploadBuffer(input, values.data() + count / 2, count / 2 * sizeof(float), count / 2 * sizeof(float));
        }
        kiln.record(scaleCall(program, {2.0f, float(r), count}, input, outputs[size_t(r)]));
    }
    kiln.flush();

    for (int r = 0; r < rounds; r++) {
        std::vector<float> seen = data(r);
        if (r % 2 == 1) {
            std::vector<float> previous = data(r - 1);
            std::copy(previous.begin(), previous.begin() + count / 2, seen.begin());
        }
        std::vector<float> expected(count);
        for (uint32_t i = 0; i < count; i++) {
            expected[i] = seen[i] * 2.0f + float(r);
        }
        int wrong = countMismatches(download<float>(kiln, outputs[size_t(r)], count), expected);
        if (wrong) {
            reportFailure(__FILE__, __LINE__, "round " + std::to_string(r) + ": " + std::to_string(wrong) +
                                              " values wrong");
        }
    }
}

// A recorded call writes A, then a partial upload into A: the upload has to land after the call's write (write after
// write from the all queue to the transfer queue), and a call recorded after it reads the merged contents.
TEST(record_upload_waw_after_call)
{
    PixelKiln kiln;
    uint64_t program = loadScale(kiln);
    const uint32_t count = 1024;
    uint64_t source = kiln.createBuffer(count * sizeof(float));
    uint64_t a = kiln.createBuffer(count * sizeof(float));
    uint64_t b = kiln.createBuffer(count * sizeof(float));
    std::vector<float> values(count);
    for (uint32_t i = 0; i < count; i++) {
        values[i] = float(i);
    }
    kiln.uploadBuffer(source, values.data(), count * sizeof(float));
    kiln.record(scaleCall(program, {1.0f, 10000.0f, count}, source, a)); // a = i + 10000
    const std::vector<float> patch(256, -7.0f);
    kiln.uploadBuffer(a, patch.data(), patch.size() * sizeof(float), 512 * sizeof(float)); // a[512..768) = -7
    kiln.record(scaleCall(program, {1.0f, 1.0f, count}, a, b)); // b = a + 1
    kiln.flush();

    std::vector<float> expectedA(count);
    for (uint32_t i = 0; i < count; i++) {
        expectedA[i] = i >= 512 && i < 768 ? -7.0f : float(i) + 10000.0f;
    }
    std::vector<float> expectedB(count);
    for (uint32_t i = 0; i < count; i++) {
        expectedB[i] = expectedA[i] + 1.0f;
    }
    CHECK_EQ(countMismatches(download<float>(kiln, a, count), expectedA), 0);
    CHECK_EQ(countMismatches(download<float>(kiln, b, count), expectedB), 0);
}

// The image version: uploadImage; record(sample it); uploadImage again; record(sample it); flush.
TEST(record_upload_war_image)
{
    PixelKiln kiln;
    uint64_t readback = loadReadback(kiln);
    const uint32_t size = 16;
    const int rounds = 6;
    uint64_t texture = kiln.createImage({size, size, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_SAMPLED});
    std::vector<uint64_t> outputs;
    for (int r = 0; r < rounds; r++) {
        outputs.push_back(kiln.createBuffer(size * size * sizeof(uint32_t)));
    }
    auto texels = [&](int round) {
        std::vector<uint32_t> values(size * size);
        for (uint32_t i = 0; i < size * size; i++) {
            values[i] = packRgba(uint32_t(round) * 40, i % 256, (i * 7 + uint32_t(round)) % 256, 255);
        }
        return values;
    };

    for (int r = 0; r < rounds; r++) {
        std::vector<uint32_t> values = texels(r);
        kiln.uploadImage(texture, values.data(), values.size() * sizeof(uint32_t));
        kiln.record(readbackCall(readback, texture, outputs[size_t(r)], size, size));
    }
    kiln.flush();
    for (int r = 0; r < rounds; r++) {
        int wrong = countMismatches(download<uint32_t>(kiln, outputs[size_t(r)], size * size), texels(r));
        if (wrong) {
            reportFailure(__FILE__, __LINE__, "round " + std::to_string(r) + ": " + std::to_string(wrong) +
                                              " texels wrong");
        }
    }
    // The texture itself holds the last upload.
    std::vector<uint32_t> last(size * size);
    kiln.downloadImage(texture, last.data(), last.size() * sizeof(uint32_t));
    CHECK_EQ(countMismatches(last, texels(rounds - 1)), 0);
}

// ---------------------------------------------------------------------------------------------------------------------
// 3. Deferred uploads read back without a flush

// Uploads (full, partial, overlapping) are only recorded; a download has to submit them in order first.
TEST(record_deferred_uploads_then_download)
{
    PixelKiln kiln;
    const uint32_t count = 1024;
    uint64_t buffer = kiln.createBuffer(count * sizeof(uint32_t));
    uint64_t other = kiln.createBuffer(count * sizeof(uint32_t));
    std::vector<uint32_t> model(count);
    std::vector<uint32_t> otherModel(count);
    auto upload = [&](uint64_t target, std::vector<uint32_t> &targetModel, uint32_t offset, uint32_t length,
                      uint32_t base) {
        std::vector<uint32_t> values(length);
        for (uint32_t i = 0; i < length; i++) {
            values[i] = base + i;
            targetModel[offset + i] = base + i;
        }
        kiln.uploadBuffer(target, values.data(), length * sizeof(uint32_t), offset * sizeof(uint32_t));
    };
    upload(buffer, model, 0, count, 0);
    upload(other, otherModel, 0, count, 50000);
    upload(buffer, model, 100, 300, 1000); // [100, 400)
    upload(buffer, model, 300, 400, 2000); // [300, 700), overlaps the previous one: this one wins
    upload(other, otherModel, 10, 20, 60000);
    upload(buffer, model, 350, 1, 3000);
    upload(buffer, model, 0, 4, 4000);
    upload(buffer, model, 0, 4, 5000); // same range twice: the second wins

    // A sub range first, then the whole buffer, then the other buffer (its uploads went with the first download).
    std::vector<uint32_t> part = download<uint32_t>(kiln, buffer, 600, 200 * sizeof(uint32_t));
    CHECK_EQ(countMismatches(part, std::vector<uint32_t>(model.begin() + 200, model.begin() + 800)), 0);
    CHECK_EQ(countMismatches(download<uint32_t>(kiln, buffer, count), model), 0);
    CHECK_EQ(countMismatches(download<uint32_t>(kiln, other, count), otherModel), 0);

    // More deferred uploads after the downloads, and one into the other buffer right before its download.
    upload(buffer, model, 900, 124, 7000);
    upload(other, otherModel, 1000, 24, 8000);
    upload(buffer, model, 901, 2, 9000);
    CHECK_EQ(countMismatches(download<uint32_t>(kiln, other, count), otherModel), 0);
    CHECK_EQ(countMismatches(download<uint32_t>(kiln, buffer, count), model), 0);

    // Images: two uploads recorded back to back, then a download without flush.
    const uint32_t size = 8;
    uint64_t image = kiln.createImage({size, size, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_SAMPLED});
    std::vector<uint32_t> first(size * size, packRgba(1, 2, 3, 4));
    std::vector<uint32_t> second(size * size);
    for (uint32_t i = 0; i < size * size; i++) {
        second[i] = packRgba(i, 255 - i, 7, 9);
    }
    kiln.uploadImage(image, first.data(), first.size() * sizeof(uint32_t));
    kiln.uploadImage(image, second.data(), second.size() * sizeof(uint32_t));
    std::vector<uint32_t> pixels(size * size);
    kiln.downloadImage(image, pixels.data(), pixels.size() * sizeof(uint32_t));
    CHECK_EQ(countMismatches(pixels, second), 0);

    // A download of a buffer that a recorded call writes, from a deferred upload: both have to be submitted.
    uint64_t program = loadDouble(kiln);
    uint64_t result = kiln.createBuffer(count * sizeof(uint32_t));
    upload(buffer, model, 0, count, 11);
    kiln.record(doubleCall(program, buffer, result, count));
    std::vector<uint32_t> expected(count);
    for (uint32_t i = 0; i < count; i++) {
        expected[i] = model[i] * 2 + 1;
    }
    CHECK_EQ(countMismatches(download<uint32_t>(kiln, result, count), expected), 0);
}

// ---------------------------------------------------------------------------------------------------------------------
// 4. / 5. Full staging rings while recording

// More than 4 MiB of uniform data recorded without a flush: the uniform ring (4096 of these 1 KiB regions) fills and has
// to submit the recorded calls, and wait for them, before reusing their regions. Call i writes i to slot i % 5000: slots
// below 1000 are written twice (the later call has to win), the others once, so neither a region reused before its call
// ran (that call would write another call's slot and value) nor a reordering goes unnoticed.
TEST(record_uniform_ring_overflow)
{
    PixelKiln kiln;
    uint64_t program = loadStore(kiln);
    const uint32_t slots = 5000;
    const uint32_t calls = 6000; // 6000 KiB of uniforms
    uint64_t output = kiln.createBuffer(slots * sizeof(uint32_t));
    const std::vector<uint32_t> unwritten(slots, 0xffffffff);
    kiln.uploadBuffer(output, unwritten.data(), slots * sizeof(uint32_t));
    struct Params {
        uint32_t index;
        uint32_t value;
        uint32_t padding[254];
    } params{};
    uint64_t firstTicket = 0;
    uint64_t lastTicket = 0;
    for (uint32_t i = 0; i < calls; i++) {
        params.index = i % slots;
        params.value = i;
        ProgramCall call{};
        call.type = PROGRAM_TYPE_COMPUTE;
        call.program = program;
        call.bindings = {{.data = &params, .size = sizeof(params)}, {.resource = output}};
        uint64_t ticket = kiln.record(call);
        CHECK(ticket > lastTicket);
        lastTicket = ticket;
        if (i == 0) {
            firstTicket = lastTicket;
        }
    }
    kiln.wait(lastTicket);
    CHECK(kiln.isComplete(firstTicket));
    std::vector<uint32_t> expected(slots);
    for (uint32_t k = 0; k < slots; k++) {
        expected[k] = k + slots < calls ? k + slots : k; // the later of calls k and k + slots
    }
    CHECK_EQ(countMismatches(download<uint32_t>(kiln, output, slots), expected), 0);
}

// More than 16 MiB of uploads recorded between recorded calls without a flush: the upload ring fills and has to submit
// the recorded uploads (not the calls) to free space. Then a single 40 MiB upload, larger than the whole ring, read by
// a recorded call, and a 5 MiB image (staged outside the ring).
TEST(record_upload_ring_overflow)
{
    PixelKiln kiln;
    uint64_t program = loadScale(kiln);
    const uint32_t count = 256 * 1024; // 1 MiB of floats per round
    const int rounds = 24;
    std::vector<uint64_t> inputs;
    std::vector<uint64_t> outputs;
    auto data = [&](int round, uint32_t i) { return float((uint32_t(round) * 7919 + i) % 4096); };
    std::vector<float> values(count);
    for (int r = 0; r < rounds; r++) {
        inputs.push_back(kiln.createBuffer(count * sizeof(float)));
        outputs.push_back(kiln.createBuffer(count * sizeof(float)));
        for (uint32_t i = 0; i < count; i++) {
            values[i] = data(r, i);
        }
        kiln.uploadBuffer(inputs.back(), values.data(), count * sizeof(float));
        kiln.record(scaleCall(program, {2.0f, float(r), count}, inputs.back(), outputs.back()));
    }

    // 40 MiB in one upload. The call reads the first 65535 groups (what every device can dispatch in x).
    const uint32_t bigCount = 10 * 1024 * 1024;
    const uint32_t callCount = 65535 * 64;
    std::vector<float> big(bigCount);
    for (uint32_t i = 0; i < bigCount; i++) {
        big[i] = float(i % 65521);
    }
    uint64_t bigInput = kiln.createBuffer(uint64_t(bigCount) * sizeof(float));
    uint64_t bigOutput = kiln.createBuffer(uint64_t(callCount) * sizeof(float));
    kiln.uploadBuffer(bigInput, big.data(), uint64_t(bigCount) * sizeof(float));
    kiln.record(scaleCall(program, {-1.0f, 3.0f, callCount}, bigInput, bigOutput));

    // 1280 x 1024 RGBA8 = 5 MiB: larger than an upload piece, so it gets a staging buffer of its own.
    uint64_t readback = loadReadback(kiln);
    const uint32_t width = 1280, height = 1024;
    std::vector<uint32_t> texels(size_t(width) * height);
    for (size_t i = 0; i < texels.size(); i++) {
        texels[i] = uint32_t(i * 2654435761u);
    }
    uint64_t texture = kiln.createImage({width, height, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_SAMPLED});
    uint64_t texelOutput = kiln.createBuffer(texels.size() * sizeof(uint32_t));
    kiln.uploadImage(texture, texels.data(), texels.size() * sizeof(uint32_t));
    kiln.record(readbackCall(readback, texture, texelOutput, width, height));
    kiln.flush();

    for (int r = 0; r < rounds; r++) {
        std::vector<float> result = download<float>(kiln, outputs[size_t(r)], count);
        int wrong = 0;
        for (uint32_t i = 0; i < count; i++) {
            wrong += result[i] != data(r, i) * 2.0f + float(r);
        }
        if (wrong) {
            reportFailure(__FILE__, __LINE__, "round " + std::to_string(r) + ": " + std::to_string(wrong) +
                                              " values wrong");
        }
    }
    std::vector<float> bigResult = download<float>(kiln, bigOutput, callCount);
    int wrongBig = 0;
    for (uint32_t i = 0; i < callCount; i++) {
        wrongBig += bigResult[i] != 3.0f - big[i];
    }
    CHECK_EQ(wrongBig, 0);
    CHECK_EQ(countMismatches(download<float>(kiln, bigInput, bigCount), big), 0); // the tail beyond the call too
    CHECK_EQ(countMismatches(download<uint32_t>(kiln, texelOutput, texels.size()), texels), 0);
}

// Large uploads and the calls reading them flushed together, one flush for a 16 MiB texture sampled by a call, one for a
// 16 MiB buffer read by a call (so neither call's wait for the transfer submission is covered by the other's). The
// copies take long enough on the transfer queue that a call not waiting for them would read stale data. Three rounds
// into the same resources: each upload also has to wait for the previous round's call.
TEST(record_large_uploads_then_calls_same_flush)
{
    PixelKiln kiln;
    uint64_t scale = loadScale(kiln);
    uint64_t readback = loadReadback(kiln);
    const uint32_t count = 65535 * 64; // just under 16 MiB, fits the upload ring in 4 pieces
    const uint32_t size = 2048; // 16 MiB of RGBA8, staged outside the ring
    uint64_t input = kiln.createBuffer(uint64_t(count) * sizeof(float));
    uint64_t texture = kiln.createImage({size, size, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_SAMPLED});
    const int rounds = 3;
    std::vector<uint64_t> outputs;
    std::vector<uint64_t> texelOutputs;
    std::vector<float> values(count);
    std::vector<uint32_t> texels(size_t(size) * size);
    for (int r = 0; r < rounds; r++) {
        outputs.push_back(kiln.createBuffer(uint64_t(count) * sizeof(float)));
        texelOutputs.push_back(kiln.createBuffer(texels.size() * sizeof(uint32_t)));
        for (uint32_t i = 0; i < count; i++) {
            values[i] = float((i + uint32_t(r) * 1000) % 65521);
        }
        for (size_t i = 0; i < texels.size(); i++) {
            texels[i] = uint32_t(i) * 2654435761u + uint32_t(r);
        }
        kiln.uploadImage(texture, texels.data(), texels.size() * sizeof(uint32_t));
        kiln.record(readbackCall(readback, texture, texelOutputs.back(), size, size));
        kiln.flush();
        kiln.uploadBuffer(input, values.data(), uint64_t(count) * sizeof(float));
        kiln.record(scaleCall(scale, {1.0f, float(r), count}, input, outputs.back()));
        kiln.flush();
    }
    for (int r = 0; r < rounds; r++) {
        std::vector<float> result = download<float>(kiln, outputs[size_t(r)], count);
        int wrong = 0;
        for (uint32_t i = 0; i < count; i++) {
            wrong += result[i] != float((i + uint32_t(r) * 1000) % 65521) + float(r);
        }
        std::vector<uint32_t> texelResult = download<uint32_t>(kiln, texelOutputs[size_t(r)], texels.size());
        int wrongTexels = 0;
        for (size_t i = 0; i < texels.size(); i++) {
            wrongTexels += texelResult[i] != uint32_t(i) * 2654435761u + uint32_t(r);
        }
        if (wrong || wrongTexels) {
            reportFailure(__FILE__, __LINE__, "round " + std::to_string(r) + ": " + std::to_string(wrong) +
                                              " values and " + std::to_string(wrongTexels) + " texels wrong");
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// 6. Flushing and waiting with little or nothing pending

TEST(record_flush_and_wait_idle_edge_cases)
{
    PixelKiln kiln;
    // Nothing ever recorded.
    kiln.flush();
    kiln.flush();
    kiln.waitIdle();
    kiln.waitIdle();

    uint64_t program = loadStore(kiln);
    const uint32_t slots = 16;
    uint64_t output = kiln.createBuffer(slots * sizeof(uint32_t));
    std::vector<uint32_t> model(slots);
    for (uint32_t i = 0; i < slots; i++) {
        model[i] = 100 + i;
    }

    // Only uploads pending.
    kiln.uploadBuffer(output, model.data(), slots * sizeof(uint32_t));
    kiln.waitIdle();
    kiln.flush();
    kiln.flush();
    CHECK_EQ(countMismatches(download<uint32_t>(kiln, output, slots), model), 0);

    // Only uploads pending, flushed twice.
    model[3] = 333;
    kiln.uploadBuffer(output, &model[3], sizeof(uint32_t), 3 * sizeof(uint32_t));
    kiln.flush();
    kiln.flush();
    kiln.waitIdle();

    // Only recorded calls pending: waitIdle submits and waits for them.
    uint64_t tickets[3];
    for (uint32_t i = 0; i < 3; i++) {
        const uint32_t params[2] = {i, 900 + i};
        tickets[i] = kiln.record(storeCall(program, params, output));
        model[i] = 900 + i;
    }
    kiln.waitIdle();
    for (uint64_t ticket : tickets) {
        CHECK(kiln.isComplete(ticket));
        CHECK(kiln.isComplete(ticket)); // polling a complete ticket again
        kiln.wait(ticket); // waiting for a complete ticket
    }
    kiln.flush();
    kiln.flush();
    CHECK(kiln.isComplete(tickets[2]));
    CHECK(!kiln.isComplete(tickets[2] + 1)); // never handed out
    CHECK_EQ(countMismatches(download<uint32_t>(kiln, output, slots), model), 0);

    // Uploads and calls pending together.
    model[5] = 55;
    kiln.uploadBuffer(output, &model[5], sizeof(uint32_t), 5 * sizeof(uint32_t));
    const uint32_t params[2] = {6, 66};
    uint64_t ticket = kiln.record(storeCall(program, params, output));
    model[6] = 66;
    kiln.waitIdle();
    CHECK(kiln.isComplete(ticket));
    CHECK_EQ(countMismatches(download<uint32_t>(kiln, output, slots), model), 0);
    kiln.waitIdle();
    kiln.flush();
}

// ---------------------------------------------------------------------------------------------------------------------
// 7. Destroying things that only unsubmitted work uses

// Buffers, images and programs destroyed while only recorded (never submitted) calls or uploads use them: their
// destruction waits for that work, which still runs correctly once flushed.
TEST(record_destroy_before_flush)
{
    PixelKiln kiln;
    uint64_t scale = loadScale(kiln);
    uint64_t readback = loadReadback(kiln);
    const uint32_t count = 1024;
    std::vector<float> values(count);
    for (uint32_t i = 0; i < count; i++) {
        values[i] = float(i);
    }

    for (int round = 0; round < 4; round++) {
        // A buffer and a program used by a recorded call only.
        uint64_t program = round % 2 ? loadScale(kiln) : scale;
        uint64_t input = kiln.createBuffer(count * sizeof(float));
        uint64_t output = kiln.createBuffer(count * sizeof(float));
        kiln.uploadBuffer(input, values.data(), count * sizeof(float));
        kiln.record(scaleCall(program, {3.0f, float(round), count}, input, output));
        kiln.destroyBuffer(input);
        if (program != scale) {
            kiln.unloadProgram(program);
        }

        // A buffer with only a deferred upload into it.
        uint64_t uploadedOnly = kiln.createBuffer(count * sizeof(float));
        kiln.uploadBuffer(uploadedOnly, values.data(), count * sizeof(float));
        kiln.destroyBuffer(uploadedOnly);

        // A texture uploaded and sampled by a recorded call only, and a large one (own staging buffer) uploaded only.
        const uint32_t size = 16;
        uint64_t texture = kiln.createImage({size, size, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_SAMPLED});
        std::vector<uint32_t> texels(size * size, packRgba(uint32_t(round), 20, 30, 255));
        kiln.uploadImage(texture, texels.data(), texels.size() * sizeof(uint32_t));
        uint64_t texelOutput = kiln.createBuffer(size * size * sizeof(uint32_t));
        kiln.record(readbackCall(readback, texture, texelOutput, size, size));
        kiln.destroyImage(texture);
        uint64_t large = kiln.createImage({1280, 1024, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_SAMPLED});
        std::vector<uint32_t> largeTexels(1280 * 1024, 0x01020304);
        kiln.uploadImage(large, largeTexels.data(), largeTexels.size() * sizeof(uint32_t));
        kiln.destroyImage(large);

        if (round % 2) {
            kiln.flush();
        }
        // The destroyed input still had to be read, the destroyed texture sampled.
        std::vector<float> result = download<float>(kiln, output, count);
        int wrong = 0;
        for (uint32_t i = 0; i < count; i++) {
            wrong += result[i] != float(i) * 3.0f + float(round);
        }
        CHECK_EQ(wrong, 0);
        CHECK_EQ(countMismatches(download<uint32_t>(kiln, texelOutput, size * size), texels), 0);
        kiln.destroyBuffer(output);
        kiln.destroyBuffer(texelOutput);
    }
    kiln.flush();
    kiln.waitIdle();

    // Everything destroyed before anything was submitted, then flushed.
    uint64_t input = kiln.createBuffer(count * sizeof(float));
    uint64_t output = kiln.createBuffer(count * sizeof(float));
    kiln.uploadBuffer(input, values.data(), count * sizeof(float));
    kiln.record(scaleCall(scale, {1.0f, 1.0f, count}, input, output));
    kiln.destroyBuffer(input);
    kiln.destroyBuffer(output);
    kiln.unloadProgram(scale);
    kiln.flush();
    kiln.waitIdle();
}

// The kiln goes away with recorded uploads and calls that were never flushed, and resources destroyed while only they
// used them.
TEST(record_destructor_with_unflushed_work)
{
    const uint32_t count = 4096;
    std::vector<float> values(count, 1.5f);
    {
        // Uploads only.
        PixelKiln kiln;
        uint64_t buffer = kiln.createBuffer(count * sizeof(float));
        kiln.uploadBuffer(buffer, values.data(), count * sizeof(float));
        uint64_t image = kiln.createImage({64, 64, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_SAMPLED});
        std::vector<uint32_t> texels(64 * 64, 0xff00ff00);
        kiln.uploadImage(image, texels.data(), texels.size() * sizeof(uint32_t));
    }
    {
        // Calls only (the upload they read was flushed).
        PixelKiln kiln;
        uint64_t program = loadScale(kiln);
        uint64_t input = kiln.createBuffer(count * sizeof(float));
        uint64_t output = kiln.createBuffer(count * sizeof(float));
        kiln.uploadBuffer(input, values.data(), count * sizeof(float));
        kiln.flush();
        for (int i = 0; i < 50; i++) {
            kiln.record(scaleCall(program, {1.0f, 1.0f, count}, i % 2 ? output : input, i % 2 ? input : output));
        }
    }
    {
        // Both, plus things destroyed while only the unflushed work uses them, and a large image upload.
        PixelKiln kiln;
        uint64_t program = loadScale(kiln);
        uint64_t readback = loadReadback(kiln);
        uint64_t input = kiln.createBuffer(count * sizeof(float));
        uint64_t output = kiln.createBuffer(count * sizeof(float));
        kiln.uploadBuffer(input, values.data(), count * sizeof(float));
        kiln.record(scaleCall(program, {2.0f, 0.0f, count}, input, output));
        kiln.uploadBuffer(input, values.data(), count * sizeof(float)); // submits the call and the first upload
        kiln.record(scaleCall(program, {2.0f, 0.0f, count}, input, output));
        uint64_t texture = kiln.createImage({1280, 1024, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_SAMPLED});
        std::vector<uint32_t> texels(1280 * 1024, 0x80808080);
        kiln.uploadImage(texture, texels.data(), texels.size() * sizeof(uint32_t));
        uint64_t texelOutput = kiln.createBuffer(texels.size() * sizeof(uint32_t));
        kiln.record(readbackCall(readback, texture, texelOutput, 1280, 1024));
        kiln.destroyBuffer(input);
        kiln.destroyImage(texture);
        kiln.unloadProgram(program);
        uint64_t extra = kiln.createBuffer(256);
        kiln.uploadBuffer(extra, values.data(), 256);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// 8. Invalid calls

// record() rejects what call() rejects, before recording anything: the calls recorded before and after a rejected one
// are unaffected and no ticket is used up.
TEST(record_rejects_invalid_calls)
{
    PixelKiln kiln;
    uint64_t program = loadStore(kiln);
    uint64_t readback = loadReadback(kiln);
    uint64_t output = kiln.createBuffer(64);
    const uint32_t zeros[16] = {};
    kiln.uploadBuffer(output, zeros, sizeof(zeros));
    uint64_t storageOnly = kiln.createImage({8, 8, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_STORAGE});
    const uint32_t first[2] = {0, 11};
    const uint32_t second[2] = {1, 22};
    const uint32_t params[2] = {3, 42};
    ProgramCall call = storeCall(program, params, output);

    uint64_t firstTicket = kiln.record(storeCall(program, first, output)); // stays recorded through the failures
    auto broken = [&](auto change) {
        ProgramCall copy = call;
        change(copy);
        return copy;
    };
    CHECK_THROWS_INVALID(kiln.record(broken([](ProgramCall &c) { c.program = 9999; })));
    CHECK_THROWS_INVALID(kiln.record(broken([](ProgramCall &c) { c.type = PROGRAM_TYPE_RASTER_DRAW; })));
    CHECK_THROWS_INVALID(kiln.record(broken([](ProgramCall &c) { c.bindings.pop_back(); })));
    CHECK_THROWS_INVALID(kiln.record(broken([](ProgramCall &c) { c.bindings.push_back({}); })));
    CHECK_THROWS_INVALID(kiln.record(broken([](ProgramCall &c) { c.bindings[0].data = nullptr; })));
    CHECK_THROWS_INVALID(kiln.record(broken([](ProgramCall &c) { c.bindings[0].size = 0; })));
    CHECK_THROWS_INVALID(kiln.record(broken([](ProgramCall &c) { c.bindings[1].resource = 12345; })));
    CHECK_THROWS_INVALID(kiln.record(broken([&](ProgramCall &c) { c.bindings[1].resource = storageOnly; })));
    CHECK_THROWS_INVALID(kiln.record(broken([](ProgramCall &c) { c.groupCountX = UINT32_MAX; })));
    CHECK_THROWS_INVALID(kiln.record(broken([](ProgramCall &c) { c.dispatchIndirectBuffer = 12345; })));
    uint32_t width = 8;
    ProgramCall sample{};
    sample.type = PROGRAM_TYPE_COMPUTE;
    sample.program = readback;
    sample.bindings = {{.resource = storageOnly}, {.resource = output}, {.data = &width, .size = sizeof(width)}};
    CHECK_THROWS_INVALID(kiln.record(sample)); // not IMAGE_USAGE_SAMPLED
    uint64_t sampled = kiln.createImage({8, 8, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_SAMPLED});
    sample.bindings[0].resource = sampled;
    sample.bindings[0].sampler.filter = static_cast<SamplerFilter>(9);
    CHECK_THROWS_INVALID(kiln.record(sample));

    // Draws.
    uint64_t draw = loadSolidDraw(kiln);
    uint64_t triangle = kiln.createBuffer(sizeof(FULL_SCREEN_TRIANGLE));
    kiln.uploadBuffer(triangle, FULL_SCREEN_TRIANGLE, sizeof(FULL_SCREEN_TRIANGLE));
    uint64_t target = kiln.createImage({16, 16, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_COLOR_TARGET});
    uint64_t otherFormat = kiln.createImage({16, 16, IMAGE_FORMAT_BGRA8_UNORM, IMAGE_USAGE_COLOR_TARGET});
    const float white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    ProgramCall drawCall = solidDrawCall(draw, target, triangle, white);
    auto brokenDraw = [&](auto change) {
        ProgramCall copy = drawCall;
        change(copy);
        return copy;
    };
    CHECK_THROWS_INVALID(kiln.record(brokenDraw([](ProgramCall &c) { c.colorTargets.clear(); })));
    CHECK_THROWS_INVALID(kiln.record(brokenDraw([&](ProgramCall &c) { c.colorTargets[0].image = otherFormat; })));
    CHECK_THROWS_INVALID(kiln.record(brokenDraw([&](ProgramCall &c) { c.colorTargets[0].image = sampled; })));
    CHECK_THROWS_INVALID(kiln.record(brokenDraw([](ProgramCall &c) { c.vertexBuffers.clear(); })));
    CHECK_THROWS_INVALID(kiln.record(brokenDraw([](ProgramCall &c) { c.indexType = INDEX_TYPE_UINT16; })));
    CHECK_THROWS_INVALID(kiln.record(brokenDraw([](ProgramCall &c) { c.drawIndirectBuffer = 12345; })));
    CHECK_THROWS_INVALID(kiln.record(brokenDraw([](ProgramCall &c) {
        c.drawState.depthCompare = static_cast<CompareOp>(42);
    })));
    CHECK_THROWS_INVALID(kiln.record(brokenDraw([](ProgramCall &c) {
        c.drawState.topology = PRIMITIVE_TOPOLOGY_POINT_LIST;
    })));
    CHECK_THROWS_INVALID(kiln.record(brokenDraw([](ProgramCall &c) {
        // Also a pipeline it hasn't drawn with: the check comes before it is built.
        c.drawState.blendEnable = true;
        c.drawState.colorWriteMask = 1u << 5;
    })));
    CHECK_THROWS_INVALID(kiln.record(brokenDraw([](ProgramCall &c) { c.viewport = Viewport{}; })));
    CHECK_THROWS_INVALID(kiln.record(brokenDraw([](ProgramCall &c) { c.scissor = Scissor{0, 0, 32, 32}; })));

    // Still usable: the failed records left no trace in the open batch or the tickets.
    uint64_t secondTicket = kiln.record(storeCall(program, second, output));
    CHECK(secondTicket > firstTicket);
    uint64_t drawTicket = kiln.record(drawCall);
    kiln.flush();
    kiln.wait(drawTicket);
    CHECK(kiln.isComplete(firstTicket));
    CHECK(kiln.isComplete(secondTicket));
    CHECK(!kiln.isComplete(drawTicket + 1));
    std::vector<uint32_t> values = download<uint32_t>(kiln, output, 4);
    CHECK_EQ(values[0], 11u);
    CHECK_EQ(values[1], 22u);
    CHECK_EQ(values[3], 0u);
    std::vector<uint8_t> pixels = downloadPixels(kiln, target, 16, 16);
    CHECK_EQ(pixelAt(pixels, 16, 8, 8), packRgba(255, 255, 255, 255));

    // And the same through call() after a failed record().
    CHECK_THROWS_INVALID(kiln.record(broken([](ProgramCall &c) { c.bindings[1].resource = 12345; })));
    kiln.call(call);
    CHECK_EQ(download<uint32_t>(kiln, output, 4)[3], 42u);
}

// ---------------------------------------------------------------------------------------------------------------------
// 9. Recorded draws read back without a flush

TEST(record_draw_then_download_image)
{
    PixelKiln kiln;
    uint64_t draw = loadSolidDraw(kiln);
    uint64_t readback = loadReadback(kiln);
    const uint32_t size = 16;
    uint64_t triangle = kiln.createBuffer(sizeof(FULL_SCREEN_TRIANGLE));
    kiln.uploadBuffer(triangle, FULL_SCREEN_TRIANGLE, sizeof(FULL_SCREEN_TRIANGLE)); // deferred too
    uint64_t target = kiln.createImage({size, size, IMAGE_FORMAT_RGBA8_UNORM,
                                        IMAGE_USAGE_COLOR_TARGET | IMAGE_USAGE_SAMPLED});
    uint64_t output = kiln.createBuffer(size * size * sizeof(uint32_t));

    const float colors[3][4] = {{1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f, 1.0f}};
    const uint32_t expected[3] = {packRgba(255, 0, 0, 255), packRgba(0, 255, 0, 255), packRgba(0, 0, 255, 255)};
    for (int round = 0; round < 3; round++) {
        kiln.record(solidDrawCall(draw, target, triangle, colors[round]));
        std::vector<uint8_t> pixels = downloadPixels(kiln, target, size, size);
        CHECK_EQ(pixelAt(pixels, size, 0, 0), expected[round]);
        CHECK_EQ(pixelAt(pixels, size, size - 1, size - 1), expected[round]);
    }

    // Draw, sample the target in a second recorded call, download the image and then the sampled copy.
    kiln.record(solidDrawCall(draw, target, triangle, colors[0]));
    kiln.record(readbackCall(readback, target, output, size, size));
    std::vector<uint8_t> pixels = downloadPixels(kiln, target, size, size);
    CHECK_EQ(pixelAt(pixels, size, 5, 9), expected[0]);
    int wrong = 0;
    for (uint32_t value : download<uint32_t>(kiln, output, size * size)) {
        wrong += value != expected[0];
    }
    CHECK_EQ(wrong, 0);

    // A recorded draw reads the vertex buffer; the upload replacing it (a small triangle in the top left corner) must
    // wait for that draw, and the next recorded draw uses the new vertices.
    uint64_t firstTarget = kiln.createImage({size, size, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_COLOR_TARGET});
    kiln.record(solidDrawCall(draw, firstTarget, triangle, colors[1]));
    const float corner[12] = {-1.0f, -1.0f, 0.0f, 1.0f, 0.0f, -1.0f, 0.0f, 1.0f, -1.0f, 0.0f, 0.0f, 1.0f};
    kiln.uploadBuffer(triangle, corner, sizeof(corner));
    kiln.record(solidDrawCall(draw, target, triangle, colors[2]));
    std::vector<uint8_t> firstPixels = downloadPixels(kiln, firstTarget, size, size);
    CHECK_EQ(pixelAt(firstPixels, size, size - 1, size - 1), expected[1]); // drawn with the full screen triangle
    pixels = downloadPixels(kiln, target, size, size);
    CHECK_EQ(pixelAt(pixels, size, 1, 1), expected[2]);
    CHECK_EQ(pixelAt(pixels, size, size - 2, size - 2), packRgba(0, 0, 0, 255));
}

// An image moving through every layout while its uses sit in the two open batches: sampled after a deferred upload,
// written as a storage image, sampled, re-uploaded (which has to wait for the recorded uses), drawn over with its
// contents loaded, sampled, downloaded. Only the download and the re-upload submit anything.
TEST(record_image_layouts_across_batches)
{
    PixelKiln kiln;
    uint64_t gradient = loadGradient(kiln);
    uint64_t readback = loadReadback(kiln);
    uint64_t draw = loadSolidDraw(kiln);
    const uint32_t size = 32;
    uint64_t image = kiln.createImage({size, size, IMAGE_FORMAT_RGBA8_UNORM,
                                       IMAGE_USAGE_SAMPLED | IMAGE_USAGE_STORAGE | IMAGE_USAGE_COLOR_TARGET});
    // Top left corner triangle, pixels with x + y <= 15.
    const float corner[12] = {-1.0f, -1.0f, 0.0f, 1.0f, 0.0f, -1.0f, 0.0f, 1.0f, -1.0f, 0.0f, 0.0f, 1.0f};
    uint64_t triangle = kiln.createBuffer(sizeof(corner));
    kiln.uploadBuffer(triangle, corner, sizeof(corner));
    std::vector<uint64_t> outputs;
    for (int i = 0; i < 4; i++) {
        outputs.push_back(kiln.createBuffer(size * size * sizeof(uint32_t)));
    }
    std::vector<uint32_t> first(size * size);
    std::vector<uint32_t> second(size * size);
    std::vector<uint32_t> gradientTexels(size * size);
    for (uint32_t i = 0; i < size * size; i++) {
        first[i] = packRgba(i % 251, 17, 99, 255);
        second[i] = packRgba(3, i % 241, 200, 128);
        gradientTexels[i] = gradientTexel(i % size, i / size);
    }
    const float green[4] = {0.0f, 1.0f, 0.0f, 1.0f};
    ProgramCall loadDraw = solidDrawCall(draw, image, triangle, green);
    loadDraw.colorTargets[0].clear = false;

    for (int round = 0; round < 3; round++) {
        kiln.uploadImage(image, first.data(), first.size() * sizeof(uint32_t)); // transfer dst
        kiln.record(readbackCall(readback, image, outputs[0], size, size)); // shader read only
        kiln.record(gradientCall(gradient, image, size, size)); // general
        kiln.record(readbackCall(readback, image, outputs[1], size, size)); // shader read only
        kiln.uploadImage(image, second.data(), second.size() * sizeof(uint32_t)); // after the recorded uses
        kiln.record(loadDraw); // color attachment, keeps the upload outside the triangle
        kiln.record(readbackCall(readback, image, outputs[2], size, size));
        if (round == 1) {
            kiln.flush();
        }
        std::vector<uint32_t> downloaded(size * size);
        kiln.downloadImage(image, downloaded.data(), downloaded.size() * sizeof(uint32_t)); // transfer src
        if (round == 2) {
            kiln.record(readbackCall(readback, image, outputs[3], size, size)); // sampled right after a download
        }

        CHECK_EQ(countMismatches(download<uint32_t>(kiln, outputs[0], size * size), first), 0);
        CHECK_EQ(countMismatches(download<uint32_t>(kiln, outputs[1], size * size), gradientTexels), 0);
        std::vector<uint32_t> drawn = download<uint32_t>(kiln, outputs[2], size * size);
        for (const std::vector<uint32_t> *result : {&drawn, &downloaded}) {
            CHECK_EQ((*result)[2 * size + 2], packRgba(0, 255, 0, 255)); // inside the triangle
            CHECK_EQ((*result)[1 * size + 12], packRgba(0, 255, 0, 255));
            CHECK_EQ((*result)[20 * size + 20], second[20 * size + 20]); // outside, the second upload
            CHECK_EQ((*result)[0 * size + 31], second[31]);
            CHECK_EQ((*result)[31 * size + 0], second[31 * size]);
        }
        if (round == 2) {
            CHECK_EQ(countMismatches(download<uint32_t>(kiln, outputs[3], size * size), downloaded), 0);
        }
    }
}

// record() and uploadBuffer() copy what they need before returning: uniform data, push constants and upload data may be
// overwritten right away although nothing is submitted until the flush.
TEST(record_copies_host_data)
{
    PixelKiln kiln;
    ComputeProgram pushProgram{};
    pushProgram.computeShader = shaderFrom(pushConstantSpirv);
    pushProgram.uniformBindings = {UNIFORM_BINDING_TYPE_STORAGE_BUFFER};
    pushProgram.pushConstantSize = 2 * sizeof(uint32_t);
    uint64_t push = kiln.loadComputeProgram(pushProgram);
    uint64_t store = loadStore(kiln);
    uint64_t scale = loadScale(kiln);

    const uint32_t slots = 64;
    uint64_t output = kiln.createBuffer(slots * sizeof(uint32_t));
    std::vector<uint32_t> host(slots);
    for (uint32_t i = 0; i < slots; i++) {
        host[i] = 7000 + i;
    }
    kiln.uploadBuffer(output, host.data(), slots * sizeof(uint32_t));
    std::vector<uint32_t> expected = host;
    std::fill(host.begin(), host.end(), 0xdeadbeef);

    uint32_t pushConstants[2];
    uint32_t params[2];
    for (uint32_t i = 0; i < 16; i++) {
        pushConstants[0] = i;
        pushConstants[1] = 100 + i;
        ProgramCall call{};
        call.type = PROGRAM_TYPE_COMPUTE;
        call.program = push;
        call.bindings = {{.resource = output}};
        call.pushConstants = pushConstants;
        kiln.record(call);
        pushConstants[0] = 0;
        pushConstants[1] = 0xdeadbeef;
        expected[i] = 100 + i;

        params[0] = 16 + i;
        params[1] = 200 + i;
        kiln.record(storeCall(store, params, output));
        params[0] = 0;
        params[1] = 0xdeadbeef;
        expected[16 + i] = 200 + i;
    }
    // A partial upload between recorded calls into the buffer they write: it must land after them.
    for (uint32_t i = 0; i < 8; i++) {
        host[i] = 300 + i;
    }
    kiln.uploadBuffer(output, host.data(), 8 * sizeof(uint32_t), 40 * sizeof(uint32_t));
    std::fill(host.begin(), host.end(), 0xdeadbeef);
    for (uint32_t i = 0; i < 8; i++) {
        expected[40 + i] = 300 + i;
    }

    // Float data for a recorded scale call, from a buffer freed before the flush.
    const uint32_t count = 256;
    uint64_t input = kiln.createBuffer(count * sizeof(float));
    uint64_t scaled = kiln.createBuffer(count * sizeof(float));
    {
        std::vector<float> values(count);
        for (uint32_t i = 0; i < count; i++) {
            values[i] = float(i);
        }
        kiln.uploadBuffer(input, values.data(), count * sizeof(float));
        ScaleParams scaleParams{3.0f, 1.0f, count};
        kiln.record(scaleCall(scale, scaleParams, input, scaled));
        scaleParams = {0.0f, 0.0f, 0};
        std::fill(values.begin(), values.end(), -1.0f);
    }
    kiln.flush();
    CHECK_EQ(countMismatches(download<uint32_t>(kiln, output, slots), expected), 0);
    std::vector<float> result = download<float>(kiln, scaled, count);
    int wrong = 0;
    for (uint32_t i = 0; i < count; i++) {
        wrong += result[i] != float(i) * 3.0f + 1.0f;
    }
    CHECK_EQ(wrong, 0);
}

// Indirect dispatch arguments from a deferred upload, then written by a recorded call and read by the next recorded
// dispatch in the same batch, then re-uploaded while that dispatch is still only recorded.
TEST(record_indirect_arguments)
{
    PixelKiln kiln;
    uint64_t scale = loadScale(kiln);
    uint64_t store = loadStore(kiln);
    const uint32_t count = 1024;
    uint64_t input = kiln.createBuffer(count * sizeof(float));
    std::vector<float> values(count);
    for (uint32_t i = 0; i < count; i++) {
        values[i] = float(i);
    }
    kiln.uploadBuffer(input, values.data(), count * sizeof(float));
    const std::vector<float> zeros(count, 0.0f);
    std::vector<uint64_t> outputs;
    for (int i = 0; i < 4; i++) {
        outputs.push_back(kiln.createBuffer(count * sizeof(float)));
        kiln.uploadBuffer(outputs.back(), zeros.data(), count * sizeof(float));
    }
    uint64_t indirect = kiln.createBuffer(sizeof(DispatchIndirectCommand));
    const DispatchIndirectCommand two{2, 1, 1};
    kiln.uploadBuffer(indirect, &two, sizeof(two));

    const ScaleParams params{1.0f, 1.0f, count};
    auto indirectScale = [&](uint64_t output) {
        ProgramCall call = scaleCall(scale, params, input, output);
        call.groupCountX = 0; // ignored
        call.dispatchIndirectBuffer = indirect;
        return kiln.record(call);
    };
    indirectScale(outputs[0]); // 2 groups
    const uint32_t five[2] = {0, 5}; // groupCountX = 5
    kiln.record(storeCall(store, five, indirect));
    indirectScale(outputs[1]); // 5 groups
    const DispatchIndirectCommand three{3, 1, 1};
    kiln.uploadBuffer(indirect, &three, sizeof(three)); // after the recorded dispatch read 5
    indirectScale(outputs[2]); // 3 groups
    const uint32_t seven[2] = {0, 7};
    kiln.record(storeCall(store, seven, indirect));
    uint64_t last = indirectScale(outputs[3]); // 7 groups
    kiln.wait(last);

    const uint32_t groups[4] = {2, 5, 3, 7};
    for (int o = 0; o < 4; o++) {
        std::vector<float> result = download<float>(kiln, outputs[size_t(o)], count);
        int wrong = 0;
        for (uint32_t i = 0; i < count; i++) {
            wrong += result[i] != (i < groups[o] * 64 ? float(i) + 1.0f : 0.0f);
        }
        if (wrong) {
            reportFailure(__FILE__, __LINE__, "output " + std::to_string(o) + ": " + std::to_string(wrong) +
                                              " values wrong");
        }
    }
    std::vector<uint32_t> command = download<uint32_t>(kiln, indirect, 3);
    CHECK_EQ(command[0], 7u);
    CHECK_EQ(command[1], 1u);
    CHECK_EQ(command[2], 1u);
}

// ---------------------------------------------------------------------------------------------------------------------
// 10. Randomized model test

// Deterministic 64-bit LCG (Knuth's MMIX constants), the high bits only.
struct Lcg {
    uint64_t state;
    explicit Lcg(uint64_t seed) : state(seed * 0x9E3779B97F4A7C15ull + 1) {}
    uint32_t next()
    {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return uint32_t(state >> 33);
    }
    uint32_t below(uint32_t n) { return next() % n; }
};

// A random mix of uploads (full, partial, larger than an upload piece), recorded and called scale.comp calls, textures
// uploaded, drawn to, written as storage images and sampled by recorded readback calls, flushes, waits, isComplete polls,
// waitIdle, buffers and textures replaced while in use and downloads, checked against a CPU model that applies every
// operation in issue order. Occasional bursts record over 16 MiB of uploads and over 4 MiB of uniforms without anything
// that submits, so both staging rings fill while both batches are open.
static void randomModelRun(uint64_t seed, int operations, int &mismatches)
{
    PixelKiln kiln;
    Lcg random(seed);
    uint64_t scale = loadScale(kiln);
    uint64_t readback = loadReadback(kiln);
    uint64_t draw = loadSolidDraw(kiln);
    uint64_t gradient = loadGradient(kiln);

    const uint32_t count = 16384; // floats a scale call processes, a multiple of 64
    const uint32_t bufferCount = 5; // buffers of `count` floats
    const uint32_t sink = bufferCount; // plus one of sinkCount floats, whose first `count` take part in calls
    const uint32_t sinkCount = 1536 * 1024; // 6 MiB: a whole upload goes in two pieces
    const uint32_t textureSize = 16;
    const uint32_t texelCount = textureSize * textureSize;
    const uint32_t textureCount = 2;
    const uint32_t pixelBufferCount = 2;

    std::vector<uint64_t> buffers(bufferCount + 1);
    std::vector<std::vector<float>> model(bufferCount + 1);
    std::vector<uint64_t> textures(textureCount);
    std::vector<std::vector<uint32_t>> textureModel(textureCount, std::vector<uint32_t>(texelCount));
    std::vector<uint64_t> pixelBuffers(pixelBufferCount);
    std::vector<std::vector<uint32_t>> pixelModel(pixelBufferCount, std::vector<uint32_t>(texelCount));
    std::vector<uint64_t> tickets;
    std::vector<uint8_t> uniforms(16384); // scale params followed by padding, to fill the uniform ring faster
    const uint64_t uniformSizes[4] = {sizeof(ScaleParams), 1024, 4096, 16384};
    uint64_t triangle = kiln.createBuffer(sizeof(FULL_SCREEN_TRIANGLE));
    kiln.uploadBuffer(triangle, FULL_SCREEN_TRIANGLE, sizeof(FULL_SCREEN_TRIANGLE));

    auto fail = [&](int op, const std::string &what, int wrong) {
        if (wrong) {
            mismatches += wrong;
            std::printf("  seed %llu operation %d: %s: %d values wrong\n", static_cast<unsigned long long>(seed), op,
                        what.c_str(), wrong);
        }
    };
    auto uploadFloats = [&](uint32_t b, uint32_t offset, uint32_t length) {
        std::vector<float> values(length);
        for (float &value : values) {
            value = float(int(random.below(129)) - 64);
        }
        std::copy(values.begin(), values.end(), model[b].begin() + offset);
        kiln.uploadBuffer(buffers[b], values.data(), length * sizeof(float), offset * sizeof(float));
    };
    auto uploadRandomRange = [&](uint32_t b, uint32_t maxLength) {
        const uint32_t size = uint32_t(model[b].size());
        const uint32_t offset = random.below(size);
        uploadFloats(b, offset, 1 + random.below(std::min(maxLength, size - offset)));
    };
    auto createFloatBuffer = [&](uint32_t b, uint32_t size) {
        buffers[b] = kiln.createBuffer(size * sizeof(float));
        model[b].assign(size, 0.0f);
        uploadFloats(b, 0, size);
    };
    auto record = [&](const ProgramCall &call, bool called) {
        tickets.push_back(called ? kiln.call(call) : kiln.record(call));
    };
    auto scaleOp = [&](uint32_t input, uint32_t output, bool called, uint64_t uniformSize) {
        float maxMagnitude = 0.0f;
        for (uint32_t i = 0; i < count; i++) {
            maxMagnitude = std::fmax(maxMagnitude, std::fabs(model[input][i]));
        }
        // Integer scales and biases keep every result exact (products are exact, so fused or not doesn't matter).
        static const float scales[5] = {-2.0f, -1.0f, 0.0f, 1.0f, 2.0f};
        const float factor = maxMagnitude < 1048576.0f ? scales[random.below(5)] : scales[1 + random.below(3)];
        const ScaleParams params{factor, float(int(random.below(33)) - 16), count};
        std::memcpy(uniforms.data(), &params, sizeof(params));
        ProgramCall call{};
        call.type = PROGRAM_TYPE_COMPUTE;
        call.program = scale;
        call.bindings = {{.data = uniforms.data(), .size = uniformSize}, {.resource = buffers[input]},
                         {.resource = buffers[output]}};
        call.groupCountX = count / 64;
        record(call, called);
        std::memset(uniforms.data(), 0xff, sizeof(params)); // already copied
        for (uint32_t i = 0; i < count; i++) {
            model[output][i] = model[input][i] * params.scale + params.bias;
        }
    };
    auto uploadTexture = [&](uint32_t t) {
        std::vector<uint32_t> texels(texelCount);
        const uint32_t base = random.next();
        const bool solid = random.below(2) == 0;
        for (uint32_t i = 0; i < texelCount; i++) {
            texels[i] = solid ? base : base * (i + 1) + i;
        }
        textureModel[t] = texels;
        kiln.uploadImage(textures[t], texels.data(), texels.size() * sizeof(uint32_t));
    };
    auto createTexture = [&](uint32_t t) {
        textures[t] = kiln.createImage({textureSize, textureSize, IMAGE_FORMAT_RGBA8_UNORM,
                                        IMAGE_USAGE_SAMPLED | IMAGE_USAGE_STORAGE | IMAGE_USAGE_COLOR_TARGET});
        uploadTexture(t);
    };

    for (uint32_t b = 0; b < bufferCount; b++) {
        createFloatBuffer(b, count);
    }
    createFloatBuffer(sink, sinkCount);
    for (uint32_t t = 0; t < textureCount; t++) {
        createTexture(t);
    }
    for (uint32_t p = 0; p < pixelBufferCount; p++) {
        pixelBuffers[p] = kiln.createBuffer(texelCount * sizeof(uint32_t));
        kiln.uploadBuffer(pixelBuffers[p], pixelModel[p].data(), texelCount * sizeof(uint32_t));
    }

    const uint32_t BURST = 660;
    for (int op = 0; op < operations; op++) {
        uint32_t kind = random.below(1000);
        if (op == operations / 3 || op == 2 * operations / 3) {
            kind = BURST; // at least two bursts per run
        }
        if (kind < 130) {
            // Upload into a small buffer: whole, or a random range.
            const uint32_t b = random.below(bufferCount);
            if (random.below(3) == 0) {
                uploadFloats(b, 0, count);
            } else {
                uploadRandomRange(b, count);
            }
        } else if (kind < 150) {
            uploadRandomRange(sink, 64 * 1024);
        } else if (kind < 430) {
            // A scale call, recorded (mostly) or called. The sink takes part now and then.
            const uint32_t buffersInCalls = random.below(6) == 0 ? bufferCount + 1 : bufferCount;
            const uint32_t input = random.below(buffersInCalls);
            const uint32_t output = (input + 1 + random.below(buffersInCalls - 1)) % buffersInCalls;
            scaleOp(input, output, kind >= 395, uniformSizes[random.below(4)]);
        } else if (kind < 470) {
            kiln.flush();
        } else if (kind < 570) {
            // Download: whole or a range of a small buffer, a range of the sink.
            const uint32_t b = random.below(8) == 0 ? sink : random.below(bufferCount);
            const uint32_t size = uint32_t(model[b].size());
            uint32_t offset = 0;
            uint32_t length = size;
            if (b == sink || random.below(2)) {
                offset = random.below(size);
                length = 1 + random.below(std::min(size - offset, 2 * count));
            }
            std::vector<float> actual = download<float>(kiln, buffers[b], length, offset * sizeof(float));
            std::vector<float> expected(model[b].begin() + offset, model[b].begin() + offset + length);
            fail(op, "download of buffer " + std::to_string(b), countMismatches(actual, expected));
        } else if (kind < 610) {
            if (!tickets.empty()) {
                const uint64_t ticket = tickets[random.below(uint32_t(tickets.size()))];
                kiln.wait(ticket);
                if (!kiln.isComplete(ticket)) {
                    fail(op, "ticket incomplete after wait", 1);
                }
            }
        } else if (kind < 650) {
            if (!tickets.empty()) {
                const uint32_t index = random.below(uint32_t(tickets.size()));
                if (kiln.isComplete(tickets[index])) {
                    // Tickets complete in order.
                    const uint32_t earlier = random.below(index + 1);
                    if (!kiln.isComplete(tickets[earlier]) || !kiln.isComplete(tickets[0])) {
                        fail(op, "earlier ticket incomplete", 1);
                    }
                }
            }
        } else if (kind < BURST) {
            kiln.waitIdle();
            if (!tickets.empty() && !kiln.isComplete(tickets.back())) {
                fail(op, "ticket incomplete after waitIdle", 1);
            }
        } else if (kind < 667) {
            // Burst: 20 MiB of uploads into ranges of the sink (which the recorded calls don't use, so nothing forces a
            // submission) and 4.5 MiB of uniforms, with calls on the small buffers recorded in between.
            for (int i = 0; i < 20; i++) {
                uploadFloats(sink, random.below(sinkCount - 256 * 1024 + 1), 256 * 1024);
                for (int j = 0; j < 14; j++) {
                    const uint32_t input = random.below(bufferCount);
                    scaleOp(input, (input + 1 + random.below(bufferCount - 1)) % bufferCount, false, 16384);
                }
            }
        } else if (kind < 690) {
            // Replace a small buffer or a texture that recorded (maybe unsubmitted) calls and uploads still use.
            if (random.below(4) == 0) {
                const uint32_t t = random.below(textureCount);
                kiln.destroyImage(textures[t]);
                createTexture(t);
            } else {
                const uint32_t b = random.below(bufferCount);
                kiln.destroyBuffer(buffers[b]);
                createFloatBuffer(b, count);
            }
        } else if (kind < 750) {
            uploadTexture(random.below(textureCount));
        } else if (kind < 830) {
            const uint32_t t = random.below(textureCount);
            const uint32_t p = random.below(pixelBufferCount);
            const bool called = random.below(4) == 0;
            record(readbackCall(readback, textures[t], pixelBuffers[p], textureSize, textureSize), called);
            pixelModel[p] = textureModel[t];
        } else if (kind < 880) {
            const uint32_t p = random.below(pixelBufferCount);
            fail(op, "download of pixel buffer " + std::to_string(p),
                 countMismatches(download<uint32_t>(kiln, pixelBuffers[p], texelCount), pixelModel[p]));
        } else if (kind < 910) {
            const uint32_t t = random.below(textureCount);
            std::vector<uint32_t> texels(texelCount);
            kiln.downloadImage(textures[t], texels.data(), texels.size() * sizeof(uint32_t));
            fail(op, "download of texture " + std::to_string(t), countMismatches(texels, textureModel[t]));
        } else if (kind < 940) {
            // A partial upload into a pixel buffer that recorded readbacks may still write.
            const uint32_t p = random.below(pixelBufferCount);
            const uint32_t offset = random.below(texelCount);
            const uint32_t length = 1 + random.below(texelCount - offset);
            std::vector<uint32_t> values(length);
            for (uint32_t &value : values) {
                value = random.next();
            }
            std::copy(values.begin(), values.end(), pixelModel[p].begin() + offset);
            kiln.uploadBuffer(pixelBuffers[p], values.data(), length * sizeof(uint32_t), offset * sizeof(uint32_t));
        } else if (kind < 965) {
            // A solid color draw into a texture (exact: every channel is a multiple of 1/255).
            const uint32_t t = random.below(textureCount);
            const uint32_t rgba = random.next();
            float color[4];
            for (int c = 0; c < 4; c++) {
                color[c] = float((rgba >> (8 * c)) & 0xff) / 255.0f;
            }
            record(solidDrawCall(draw, textures[t], triangle, color), random.below(4) == 0);
            textureModel[t].assign(texelCount, rgba);
        } else if (kind < 990) {
            // The texture written as a storage image.
            const uint32_t t = random.below(textureCount);
            record(gradientCall(gradient, textures[t], textureSize, textureSize), random.below(4) == 0);
            for (uint32_t i = 0; i < texelCount; i++) {
                textureModel[t][i] = gradientTexel(i % textureSize, i / textureSize);
            }
        } else {
            // The whole sink, 6 MiB in two upload pieces.
            uploadFloats(sink, 0, sinkCount);
        }
    }

    for (uint32_t b = 0; b <= bufferCount; b++) {
        fail(operations, "final download of buffer " + std::to_string(b),
             countMismatches(download<float>(kiln, buffers[b], uint32_t(model[b].size())), model[b]));
    }
    for (uint32_t p = 0; p < pixelBufferCount; p++) {
        fail(operations, "final download of pixel buffer " + std::to_string(p),
             countMismatches(download<uint32_t>(kiln, pixelBuffers[p], texelCount), pixelModel[p]));
    }
    for (uint32_t t = 0; t < textureCount; t++) {
        std::vector<uint32_t> texels(texelCount);
        kiln.downloadImage(textures[t], texels.data(), texels.size() * sizeof(uint32_t));
        fail(operations, "final download of texture " + std::to_string(t), countMismatches(texels, textureModel[t]));
    }
    kiln.waitIdle();
    for (uint64_t ticket : tickets) {
        if (!kiln.isComplete(ticket)) {
            fail(operations, "ticket incomplete at the end", 1);
            break;
        }
    }
}

TEST(record_random_model)
{
    int mismatches = 0;
    for (uint64_t seed : {1u, 2u, 3u}) {
        randomModelRun(seed, 1500, mismatches);
    }
    CHECK_EQ(mismatches, 0);
}

// Image uploads over 4 MiB are staged in buffers of their own. Recorded without a flush, the uploads are submitted each
// time those add up to 16 MiB (here every third image) instead of piling up until the flush, while the calls reading
// the images stay recorded; every call still sees its own image.
TEST(record_large_image_uploads_accumulate)
{
    PixelKiln kiln;
    uint64_t readback = loadReadback(kiln);
    const uint32_t size = 1184; // 5.35 MiB of RGBA8
    const int images = 10;
    auto texels = [&](int image) {
        std::vector<uint32_t> values(size_t(size) * size);
        for (size_t i = 0; i < values.size(); i++) {
            values[i] = uint32_t(i) * 2246822519u + uint32_t(image) * 3266489917u;
        }
        return values;
    };
    std::vector<uint64_t> textures;
    std::vector<uint64_t> outputs;
    uint64_t lastTicket = 0;
    for (int image = 0; image < images; image++) {
        textures.push_back(kiln.createImage({size, size, IMAGE_FORMAT_RGBA8_UNORM, IMAGE_USAGE_SAMPLED}));
        outputs.push_back(kiln.createBuffer(uint64_t(size) * size * sizeof(uint32_t)));
        std::vector<uint32_t> values = texels(image);
        kiln.uploadImage(textures.back(), values.data(), values.size() * sizeof(uint32_t));
        lastTicket = kiln.record(readbackCall(readback, textures.back(), outputs.back(), size, size));
    }
    kiln.flush();
    kiln.wait(lastTicket);
    for (int image = 0; image < images; image++) {
        int wrong = countMismatches(download<uint32_t>(kiln, outputs[size_t(image)], size_t(size) * size),
                                    texels(image));
        if (wrong) {
            reportFailure(__FILE__, __LINE__, "image " + std::to_string(image) + ": " + std::to_string(wrong) +
                                              " texels wrong");
        }
        kiln.destroyImage(textures[size_t(image)]);
    }
}
