#include "GpuVisibility.hpp"

#include "libslic3r/AABBTreeWide.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <webgpu/webgpu.h>
#include <webgpu/wgpu.h>

#include <boost/dll/runtime_symbol_info.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/log/trivial.hpp>
#include <boost/system/error_code.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
    #include <windows.h>
#else
    #include <dlfcn.h>
#endif

namespace Slic3r {

namespace {

// u, v and w = det - u - v below have the sign of det where the ray passes through the triangle. An error bound goes with each
// of them: ERR times the lengths that it scales with covers the rounding here, that of the directions, which the CPU rounds on
// its own, and that of the normal the CPU takes the side from. It is about three times the error that can add up.
constexpr const char *SHADER = R"(
struct Node { lo: array<vec4f, 3>, hi: array<vec4f, 3>, children: vec4i }
struct Triangle { v0: vec4f, v1: vec4f, v2: vec4f }
struct Sample { o: array<f32, 3>, x: array<f32, 3>, y: array<f32, 3>, z: array<f32, 3> }
struct Params { samples: u32, rays: u32, pad0: u32, pad1: u32, directions: array<vec4f, 32> }

@group(0) @binding(0) var<storage, read> nodes: array<Node>;
@group(0) @binding(1) var<storage, read> triangles: array<Triangle>;
@group(0) @binding(2) var<storage, read> samples: array<Sample>;
@group(0) @binding(3) var<uniform> params: Params;
@group(0) @binding(4) var<storage, read_write> results: array<vec2u>;

const ERR = 3e-6;
// Of intersect_triangle() on the CPU.
const EPS = 1e-6;
const FAR = 1e30;
const STACK_SIZE = 64;

const MISSED = 0u;
const BLOCKED = 1u;
const UNCERTAIN = 2u;

fn inverse(d: f32) -> f32 {
    return select(1.0 / d, select(1e18, -1e18, d < 0.0), abs(d) < 1e-18);
}

fn cast_ray(o: vec3f, d: vec3f) -> u32 {
    let inv = vec3f(inverse(d.x), inverse(d.y), inverse(d.z));
    // The nearest distance at which the ray may hit the front or the back of a triangle, and the farthest one of its first hit
    // among the certain hits.
    var front = FAR;
    var back = FAR;
    var first = FAR;

    var stack_node: array<i32, STACK_SIZE>;
    var stack_t: array<f32, STACK_SIZE>;
    var size = 1;
    stack_node[0] = 0;
    stack_t[0] = 0.0;
    while (size > 0) {
        size -= 1;
        let n = stack_node[size];
        if (stack_t[size] > first) { continue; }
        if (n >= 0) {
            var t_in = vec4f(0.0);
            var t_out = vec4f(FAR);
            for (var a = 0; a < 3; a++) {
                let t0 = (nodes[n].lo[a] - o[a]) * inv[a];
                let t1 = (nodes[n].hi[a] - o[a]) * inv[a];
                t_in = max(t_in, min(t0, t1));
                t_out = min(t_out, max(t0, t1));
            }
            t_in *= 1.0 - 2e-6;
            t_out *= 1.0 + 2e-6;
            let begin = size;
            for (var i = 0; i < 4; i++) {
                // Unused children have an empty box.
                if (nodes[n].lo[0][i] > nodes[n].hi[0][i] || t_in[i] > t_out[i] || t_in[i] > first) { continue; }
                if (size == STACK_SIZE) { return UNCERTAIN; }
                // The nearest one on top.
                var at = size;
                while (at > begin && stack_t[at - 1] < t_in[i]) {
                    stack_node[at] = stack_node[at - 1];
                    stack_t[at] = stack_t[at - 1];
                    at -= 1;
                }
                stack_node[at] = nodes[n].children[i];
                stack_t[at] = t_in[i];
                size += 1;
            }
            continue;
        }
        let v0 = triangles[~n].v0.xyz;
        let e1 = triangles[~n].v1.xyz - v0;
        let e2 = triangles[~n].v2.xyz - v0;
        let t = o - v0;
        let p = cross(d, e2);
        let q = cross(t, e1);
        let det = dot(e1, p);
        let u = dot(t, p);
        let v = dot(d, q);
        let w = det - u - v;
        let tn = dot(e2, q);
        let l1 = ERR * length(e1);
        let l2 = length(e2);
        let lt = length(t);
        let det_err = l1 * l2;
        let u_err = ERR * lt * l2;
        let v_err = l1 * lt;
        let w_err = det_err + u_err + v_err;
        let t_err = det_err * lt;
        // The ray hits the front if det is positive, the back if it is negative.
        for (var side = 1.0; side > -2.0; side -= 2.0) {
            let s_det = det * side;
            let s_tn = tn * side;
            if (s_det + det_err <= EPS || u * side < -u_err || v * side < -v_err || w * side < -w_err || s_tn < -t_err) { continue; }
            let nearest = max(s_tn - t_err, 0.0) / (s_det + det_err) * (1.0 - 2e-6);
            if (side > 0.0) { front = min(front, nearest); } else { back = min(back, nearest); }
            if (s_det - det_err > EPS && u * side > u_err && v * side > v_err && w * side > w_err && s_tn > t_err) {
                first = min(first, (s_tn + t_err) / (s_det - det_err) * (1.0 + 2e-6));
            }
        }
    }
    if (first == FAR) {
        return select(UNCERTAIN, MISSED, front == FAR && back == FAR);
    }
    if (front <= first && back <= first) { return UNCERTAIN; }
    return select(MISSED, BLOCKED, front <= first);
}

@compute @workgroup_size(64)
fn main(@builtin(global_invocation_id) id: vec3u) {
    if (id.x >= params.samples) { return; }
    let s = samples[id.x];
    let o = vec3f(s.o[0], s.o[1], s.o[2]);
    let x = vec3f(s.x[0], s.x[1], s.x[2]);
    let y = vec3f(s.y[0], s.y[1], s.y[2]);
    let z = vec3f(s.z[0], s.z[1], s.z[2]);
    var rays = vec2u(0u);
    for (var i = 0u; i < params.rays; i++) {
        let a = params.directions[i];
        let hit = cast_ray(o, a.x * x + a.y * y + a.z * z);
        if (hit == BLOCKED) { rays.x |= 1u << i; }
        if (hit == UNCERTAIN) { rays.y |= 1u << i; }
    }
    results[id.x] = rays;
}
)";

// As in the shader.
struct GpuNode
{
    std::array<std::array<float, 4>, 3> lo, hi;
    std::array<int32_t, 4>              children;
};
struct GpuTriangle
{
    std::array<std::array<float, 4>, 3> vertices;
};
struct GpuParams
{
    uint32_t                                                      samples, rays, pad0, pad1;
    std::array<std::array<float, 4>, GpuVisibility::MAX_RAYS>     directions;
};
static_assert(sizeof(GpuNode) == 112 && sizeof(GpuTriangle) == 48 && sizeof(GpuVisibility::Sample) == 48 && sizeof(GpuVisibility::Rays) == 8);

std::string to_string(const WGPUStringView &view)
{
    return view.data == nullptr ? std::string() : view.length == WGPU_STRLEN ? std::string(view.data) : std::string(view.data, view.length);
}
WGPUStringView to_view(std::string_view text) { return { text.data(), text.size() }; }

#define SLIC3R_WGPU_FUNCTIONS(X) \
    X(CreateInstance) X(InstanceRequestAdapter) X(AdapterGetInfo) X(AdapterInfoFreeMembers) X(AdapterRequestDevice) X(AdapterGetLimits) \
    X(DeviceGetQueue) X(DeviceCreateShaderModule) X(DeviceCreateComputePipeline) X(ComputePipelineGetBindGroupLayout) \
    X(DeviceCreateBuffer) X(DeviceCreateBindGroup) X(DeviceCreateCommandEncoder) X(CommandEncoderBeginComputePass) \
    X(ComputePassEncoderSetPipeline) X(ComputePassEncoderSetBindGroup) X(ComputePassEncoderDispatchWorkgroups) X(ComputePassEncoderEnd) \
    X(CommandEncoderCopyBufferToBuffer) X(CommandEncoderFinish) X(QueueWriteBuffer) X(QueueSubmit) X(BufferMapAsync) \
    X(BufferGetConstMappedRange) X(BufferUnmap) X(DevicePoll) X(BufferRelease) X(BindGroupRelease) X(CommandEncoderRelease) \
    X(ComputePassEncoderRelease) X(CommandBufferRelease)

// The functions of the library, which is loaded at run time, so that a system without it or its dependencies still runs the slicer.
struct Api
{
#define SLIC3R_WGPU_MEMBER(name) decltype(&::wgpu##name) name{ nullptr };
    SLIC3R_WGPU_FUNCTIONS(SLIC3R_WGPU_MEMBER)
#undef SLIC3R_WGPU_MEMBER

    bool load()
    {
#if defined(_WIN32)
        const char *file = "wgpu_native.dll";
#elif defined(__APPLE__)
        const char *file = "libwgpu_native.dylib";
#else
        const char *file = "libwgpu_native.so";
#endif
        // Only next to the program or where its other libraries are, never from the search path of the system.
        boost::system::error_code     ec;
        const boost::filesystem::path program = boost::dll::program_location(ec).parent_path();
        if (ec)
            return false;
        void *library = nullptr;
        for (const boost::filesystem::path &folder : { program, program.parent_path() / "lib", program.parent_path() / "Frameworks" }) {
            const boost::filesystem::path path = folder / file;
            if (library != nullptr || !boost::filesystem::exists(path, ec))
                continue;
#ifdef _WIN32
            library = reinterpret_cast<void*>(::LoadLibraryExW(path.wstring().c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH));
#else
            library = ::dlopen(path.string().c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
        }
        if (library == nullptr)
            return false;
        const auto get = [library](const char *name) {
#ifdef _WIN32
            return reinterpret_cast<void*>(::GetProcAddress(static_cast<HMODULE>(library), name));
#else
            return ::dlsym(library, name);
#endif
        };
        bool complete = true;
#define SLIC3R_WGPU_LOAD(name) complete &= (name = reinterpret_cast<decltype(name)>(get("wgpu" #name))) != nullptr;
        SLIC3R_WGPU_FUNCTIONS(SLIC3R_WGPU_LOAD)
#undef SLIC3R_WGPU_LOAD
        return complete;
    }
};

class Device
{
public:
    bool open()
    {
        // "off", or "any" to accept a software device too, for testing.
        const char *setting = std::getenv("ORCA_GPU");
        const std::string_view mode = setting == nullptr ? "" : setting;
        if (mode == "off") {
            BOOST_LOG_TRIVIAL(info) << "GPU: switched off by ORCA_GPU";
            return false;
        }
        if (!api.load()) {
            BOOST_LOG_TRIVIAL(info) << "GPU: no usable wgpu_native library, using the CPU";
            return false;
        }

        // OpenGL is left out: it is slow to start, and the program draws with it.
        WGPUInstanceExtras extras{};
        extras.chain.sType = static_cast<WGPUSType>(WGPUSType_InstanceExtras);
        extras.backends    = WGPUInstanceBackend_Primary;
        WGPUInstanceDescriptor instance_descriptor{};
        instance_descriptor.nextInChain = &extras.chain;
        const WGPUInstance instance     = api.CreateInstance(&instance_descriptor);
        if (instance == nullptr)
            return false;

        WGPURequestAdapterOptions options{};
        options.powerPreference      = WGPUPowerPreference_HighPerformance;
        WGPUAdapter                    adapter = nullptr;
        WGPURequestAdapterCallbackInfo on_adapter{};
        on_adapter.mode     = WGPUCallbackMode_AllowSpontaneous;
        on_adapter.callback = [](WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView, void *out, void *) {
            if (status == WGPURequestAdapterStatus_Success)
                *static_cast<WGPUAdapter*>(out) = adapter;
        };
        on_adapter.userdata1 = &adapter;
        // The library calls back before it returns.
        api.InstanceRequestAdapter(instance, &options, on_adapter);
        if (adapter == nullptr) {
            BOOST_LOG_TRIVIAL(info) << "GPU: none found, using the CPU";
            return false;
        }

        WGPUAdapterInfo info{};
        api.AdapterGetInfo(adapter, &info);
        name                 = to_string(info.device);
        const bool software  = info.adapterType == WGPUAdapterType_CPU;
        api.AdapterInfoFreeMembers(info);
        if (software && mode != "any") {
            BOOST_LOG_TRIVIAL(info) << "GPU: " << name << " runs on the CPU, not used";
            return false;
        }

        WGPUDeviceDescriptor device_descriptor{};
        // Without these, the library ends the program on an error.
        device_descriptor.uncapturedErrorCallbackInfo.callback = [](WGPUDevice const *, WGPUErrorType, WGPUStringView message, void *failed, void *) {
            BOOST_LOG_TRIVIAL(warning) << "GPU: " << to_string(message);
            static_cast<std::atomic<bool>*>(failed)->store(true);
        };
        device_descriptor.uncapturedErrorCallbackInfo.userdata1 = &m_failed;
        device_descriptor.deviceLostCallbackInfo.mode           = WGPUCallbackMode_AllowSpontaneous;
        device_descriptor.deviceLostCallbackInfo.callback = [](WGPUDevice const *, WGPUDeviceLostReason, WGPUStringView message, void *failed, void *) {
            BOOST_LOG_TRIVIAL(warning) << "GPU: lost: " << to_string(message);
            static_cast<std::atomic<bool>*>(failed)->store(true);
        };
        device_descriptor.deviceLostCallbackInfo.userdata1 = &m_failed;
        WGPURequestDeviceCallbackInfo on_device{};
        on_device.mode     = WGPUCallbackMode_AllowSpontaneous;
        on_device.callback = [](WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message, void *out, void *) {
            if (status == WGPURequestDeviceStatus_Success)
                *static_cast<WGPUDevice*>(out) = device;
            else
                BOOST_LOG_TRIVIAL(warning) << "GPU: " << to_string(message);
        };
        on_device.userdata1 = &device;
        api.AdapterRequestDevice(adapter, &device_descriptor, on_device);
        if (device == nullptr)
            return false;
        queue = api.DeviceGetQueue(device);

        WGPUShaderSourceWGSL source{};
        source.chain.sType = WGPUSType_ShaderSourceWGSL;
        source.code        = to_view(SHADER);
        WGPUShaderModuleDescriptor module_descriptor{};
        module_descriptor.nextInChain = &source.chain;
        WGPUComputePipelineDescriptor pipeline_descriptor{};
        pipeline_descriptor.compute.module     = api.DeviceCreateShaderModule(device, &module_descriptor);
        pipeline_descriptor.compute.entryPoint = to_view("main");
        if (failed())
            return false;
        pipeline = api.DeviceCreateComputePipeline(device, &pipeline_descriptor);
        if (failed())
            return false;
        layout  = api.ComputePipelineGetBindGroupLayout(pipeline, 0);
        samples = create_buffer(GpuVisibility::MAX_SAMPLES * sizeof(GpuVisibility::Sample), WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        params  = create_buffer(sizeof(GpuParams), WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
        results = create_buffer(GpuVisibility::MAX_SAMPLES * sizeof(GpuVisibility::Rays), WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc);
        readback = create_buffer(GpuVisibility::MAX_SAMPLES * sizeof(GpuVisibility::Rays), WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
        if (failed())
            return false;
        BOOST_LOG_TRIVIAL(info) << "GPU: using " << name;
        return true;
    }

    WGPUBuffer create_buffer(size_t size, WGPUBufferUsage usage)
    {
        WGPUBufferDescriptor descriptor{};
        descriptor.size  = size;
        descriptor.usage = usage;
        return api.DeviceCreateBuffer(device, &descriptor);
    }

    bool failed() const { return m_failed; }
    void fail() { m_failed = true; }

    Api                 api;
    std::string         name;
    WGPUDevice          device{ nullptr };
    WGPUQueue           queue{ nullptr };
    WGPUComputePipeline pipeline{ nullptr };
    WGPUBindGroupLayout layout{ nullptr };
    // For one cast at a time.
    WGPUBuffer          samples{ nullptr }, params{ nullptr }, results{ nullptr }, readback{ nullptr };
    std::mutex          mutex;

private:
    std::atomic<bool> m_failed{ false };
};

class GpuScene : public GpuVisibility::Scene
{
public:
    GpuScene(Device &device, const std::vector<GpuNode> &nodes, const std::vector<GpuTriangle> &triangles, const GpuParams &params)
        : m_device(device), m_params(params)
    {
        std::lock_guard<std::mutex> lock(device.mutex);
        m_nodes     = upload(nodes);
        m_triangles = upload(triangles);
        if (device.failed())
            return;

        const std::array<std::pair<WGPUBuffer, size_t>, 5> buffers{{
            { m_nodes, nodes.size() * sizeof(GpuNode) },
            { m_triangles, triangles.size() * sizeof(GpuTriangle) },
            { device.samples, GpuVisibility::MAX_SAMPLES * sizeof(GpuVisibility::Sample) },
            { device.params, sizeof(GpuParams) },
            { device.results, GpuVisibility::MAX_SAMPLES * sizeof(GpuVisibility::Rays) },
        }};
        std::array<WGPUBindGroupEntry, 5> entries{};
        for (size_t i = 0; i < entries.size(); ++i) {
            entries[i].binding = uint32_t(i);
            entries[i].buffer  = buffers[i].first;
            entries[i].size    = buffers[i].second;
        }
        WGPUBindGroupDescriptor descriptor{};
        descriptor.layout     = device.layout;
        descriptor.entryCount = entries.size();
        descriptor.entries    = entries.data();
        m_bind_group          = device.api.DeviceCreateBindGroup(device.device, &descriptor);
    }

    ~GpuScene() override
    {
        if (m_bind_group != nullptr)
            m_device.api.BindGroupRelease(m_bind_group);
        for (WGPUBuffer buffer : { m_nodes, m_triangles })
            if (buffer != nullptr)
                m_device.api.BufferRelease(buffer);
    }

    bool cast(const GpuVisibility::Sample *samples, size_t count, std::vector<GpuVisibility::Rays> &out) override
    {
        std::lock_guard<std::mutex> lock(m_device.mutex);
        if (count == 0 || count > GpuVisibility::MAX_SAMPLES || m_device.failed())
            return false;
        const Api   &api  = m_device.api;
        const size_t size = count * sizeof(GpuVisibility::Rays);

        m_params.samples = uint32_t(count);
        api.QueueWriteBuffer(m_device.queue, m_device.samples, 0, samples, count * sizeof(GpuVisibility::Sample));
        api.QueueWriteBuffer(m_device.queue, m_device.params, 0, &m_params, sizeof(m_params));
        const WGPUCommandEncoder     encoder = api.DeviceCreateCommandEncoder(m_device.device, nullptr);
        const WGPUComputePassEncoder pass    = api.CommandEncoderBeginComputePass(encoder, nullptr);
        api.ComputePassEncoderSetPipeline(pass, m_device.pipeline);
        api.ComputePassEncoderSetBindGroup(pass, 0, m_bind_group, 0, nullptr);
        api.ComputePassEncoderDispatchWorkgroups(pass, uint32_t((count + 63) / 64), 1, 1);
        api.ComputePassEncoderEnd(pass);
        api.ComputePassEncoderRelease(pass);
        api.CommandEncoderCopyBufferToBuffer(encoder, m_device.results, 0, m_device.readback, 0, size);
        const WGPUCommandBuffer commands = api.CommandEncoderFinish(encoder, nullptr);
        api.CommandEncoderRelease(encoder);
        if (m_device.failed())
            return false;
        api.QueueSubmit(m_device.queue, 1, &commands);
        api.CommandBufferRelease(commands);

        std::atomic<bool>         mapped{ false };
        WGPUBufferMapCallbackInfo on_mapped{};
        on_mapped.mode     = WGPUCallbackMode_AllowSpontaneous;
        on_mapped.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *mapped, void *) {
            static_cast<std::atomic<bool>*>(mapped)->store(status == WGPUMapAsyncStatus_Success);
        };
        on_mapped.userdata1 = &mapped;
        api.BufferMapAsync(m_device.readback, WGPUMapMode_Read, 0, size, on_mapped);
        // Waits for the GPU and calls back.
        api.DevicePoll(m_device.device, true, nullptr);
        const void *data = mapped && !m_device.failed() ? api.BufferGetConstMappedRange(m_device.readback, 0, size) : nullptr;
        if (data == nullptr) {
            m_device.fail();
            return false;
        }
        out.resize(count);
        memcpy(out.data(), data, size);
        api.BufferUnmap(m_device.readback);
        return !m_device.failed();
    }

private:
    template<typename T> WGPUBuffer upload(const std::vector<T> &data)
    {
        const size_t     size   = data.size() * sizeof(T);
        const WGPUBuffer buffer = m_device.create_buffer(size, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        if (buffer != nullptr && !m_device.failed())
            m_device.api.QueueWriteBuffer(m_device.queue, buffer, 0, data.data(), size);
        return buffer;
    }

    Device       &m_device;
    GpuParams     m_params;
    WGPUBuffer    m_nodes{ nullptr }, m_triangles{ nullptr };
    WGPUBindGroup m_bind_group{ nullptr };
};

// Never destroyed: a driver may already be gone when the static objects are.
std::shared_future<Device*> &device_future()
{
    static std::shared_future<Device*> *future = new std::shared_future<Device*>(std::async(std::launch::async, []() -> Device* {
        try {
            auto device = std::make_unique<Device>();
            // A device that failed half way is kept as well, the library may still call back to it.
            Device *kept = device.release();
            return kept->open() ? kept : nullptr;
        } catch (const std::exception &ex) {
            BOOST_LOG_TRIVIAL(warning) << "GPU: " << ex.what();
            return nullptr;
        }
    }));
    return *future;
}

} // namespace

void GpuVisibility::prepare() { device_future(); }

std::string GpuVisibility::wait_for_device()
{
    const Device *device = device_future().get();
    return device == nullptr || device->failed() ? std::string() : device->name;
}

std::unique_ptr<GpuVisibility::Scene> GpuVisibility::make_scene(const AABBTreeIndirect::WideRayTree &tree, const indexed_triangle_set &triangles,
                                                                const std::vector<Vec3f> &directions)
{
    if (device_future().wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return nullptr;
    Device *device = device_future().get();
    // The storage buffer size that every device supports.
    constexpr size_t max_size = size_t(128) << 20;
    if (device == nullptr || device->failed() || tree.nodes().empty() || directions.size() > MAX_RAYS ||
        tree.nodes().size() * sizeof(GpuNode) > max_size || tree.leaves().size() * sizeof(GpuTriangle) > max_size)
        return nullptr;

    // Single precision, and directions that differ from those of the CPU in their last digits, move a ray by this much at most.
    float extent = 0.f;
    for (const AABBTreeIndirect::WideRayTree::Lanes &plane : tree.nodes().front().planes)
        extent = std::max(extent, plane.abs().maxCoeff());
    const float pad = 1e-5f * extent + 1e-5f;

    std::vector<GpuNode> nodes(tree.nodes().size());
    for (size_t n = 0; n < nodes.size(); ++n) {
        const AABBTreeIndirect::WideRayTree::Node &source = tree.nodes()[n];
        for (int i = 0; i < 4; ++i) {
            const bool used = i < source.num_children;
            for (int axis = 0; axis < 3; ++axis) {
                nodes[n].lo[axis][i] = used ? source.planes[axis](i) - pad : 1.f;
                nodes[n].hi[axis][i] = used ? source.planes[axis + 3](i) + pad : -1.f;
            }
            nodes[n].children[i] = used ? source.children[i] : 0;
        }
    }
    std::vector<GpuTriangle> leaves(tree.leaves().size());
    for (size_t i = 0; i < leaves.size(); ++i)
        for (int j = 0; j < 3; ++j) {
            const auto &vertex    = triangles.vertices[triangles.indices[tree.leaves()[i]](j)];
            leaves[i].vertices[j] = { vertex.x(), vertex.y(), vertex.z(), 0.f };
        }
    GpuParams params{};
    params.rays = uint32_t(directions.size());
    for (size_t i = 0; i < directions.size(); ++i)
        params.directions[i] = { directions[i].x(), directions[i].y(), directions[i].z(), 0.f };

    auto scene = std::make_unique<GpuScene>(*device, nodes, leaves, params);
    return device->failed() ? nullptr : std::move(scene);
}

} // namespace Slic3r
