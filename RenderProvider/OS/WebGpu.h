#ifndef RENDERPROVIDER_WEBGPU_H__
#define RENDERPROVIDER_WEBGPU_H__

#if defined(__EMSCRIPTEN__)

#include "../../../ontology.h"
#include "../RenderProvider/Mesh.h"
#include "../RenderProvider/SceneTaker.h"

#include <emscripten.h>
#include <emscripten/em_asm.h>
#include <emscripten/threading.h>

#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

/*
 * THE BROWSER'S GPU. WebGPU is a JavaScript API and its objects live on the
 * page's thread, so this is the page's half, as text, installed once into
 * Module.etcsGpu. (Text and not an EM_ASM block: that is a macro argument, and
 * a comma outside parentheses splits it.)
 *
 *   ask(at)     start asking for a device. The int32 at `at` says how it went:
 *               0 not yet, above 0 there is one (a new number for a new one),
 *               -1 there is none.
 *   close(at)   that address is going away: nothing is written there again.
 *   draw(hdr)   one scene into a canvas of its own, and the canvas, or null
 *               when the device in the header is not the one there is now.
 *   again(at)   the same device under a new number, so that whoever has a
 *               picture from it draws it again.
 *   drop(at, id)  what one surface kept on the device.
 *   flat(hdr)   one flat frame (SceneTaker.h) into a canvas of its own, and the
 *               canvas, or null as draw does.
 *
 * A DEVICE THAT DRAWS ON THE CPU IS NONE (soft): the host raster is there
 * already, and a frame that says "gpu" has to be one.
 *
 * A LOST DEVICE IS ASKED FOR AGAIN, twice at most for as long as the page is
 * open: a second after the first loss or refusal, two after the next. Then the
 * page stays on the host until it is loaded again. A device whose frame threw or
 * was refused is given up the same way. While there is none the number is 0, or
 * -1 for good, and the surfaces draw on the host.
 *
 * THE PICTURE is the host raster's (Scene3D::rasterBox, rasterMesh, softMesh):
 *   - a triangle's shade is its first corner's, by shadeOf
 *   - a solid with a corner past the far plane is left out, and a soft one
 *     with a corner before the near one. A vertex has to see its whole
 *     triangle for that, so the shader reads corners out of the mesh itself
 *   - depth is near / z, largest nearest, which is linear on the screen as the
 *     host's 1 / z is, and the first of two equals stays
 *   - a glow is added and smoke is laid over, by the share it has at a corner,
 *     which is linear on the screen too
 */
static const char* const RP_WEBGPU_JS = R"JS(
const all = {};
const heap = () => Module.etcsHeap();
// A flat frame: quads in painter's order, each one colour or a picture's own
// pixels, one for one. Blended as the host does: source over, straight alpha.
const FLAT = `
@group(0) @binding(0) var<uniform> size: vec4f;
@group(1) @binding(0) var picture: texture_2d<f32>;
struct Out {
  @builtin(position) at: vec4f,
  @location(0) @interpolate(flat) shift: vec2i,
  @location(1) @interpolate(flat) col: vec4f,
  @location(2) @interpolate(flat) opacity: f32,
};
@vertex fn vs(@builtin(vertex_index) i: u32, @location(0) box: vec4i, @location(1) src: vec2i,
              @location(2) col: vec4f, @location(3) opacity: f32) -> Out {
  let corner = vec2f(f32((0x32u >> i) & 1u), f32((0x2cu >> i) & 1u));
  let p = vec2f(box.xy) + corner * vec2f(box.zw);
  var o: Out;
  o.at = vec4f(p.x / size.x * 2.0 - 1.0, 1.0 - p.y / size.y * 2.0, 0.0, 1.0);
  o.shift = src - box.xy;
  o.col = col;
  o.opacity = opacity;
  return o;
}
@fragment fn solid(o: Out) -> @location(0) vec4f { return o.col; }
// The host takes floor(alpha * opacity), in bytes.
@fragment fn pictured(o: Out) -> @location(0) vec4f {
  let t = textureLoad(picture, vec2i(o.at.xy) + o.shift, 0);
  return vec4f(t.rgb, floor(floor(t.a * 255.0 + 0.5) * o.opacity) / 255.0);
}
`;
const WGSL = `
struct View { eye: vec4f, fwd: vec4f, right: vec4f, up: vec4f, clear: vec4f, behind: vec4f };
struct Node { pos: vec4f, half: vec4f, turn: vec4f, col: vec4f };
@group(0) @binding(0) var<uniform> view: View;
@group(0) @binding(1) var<storage, read> nodes: array<Node>;
@group(1) @binding(0) var<storage, read> corners: array<f32>;
@group(1) @binding(1) var<storage, read> index: array<u32>;
struct Out {
  @builtin(position) at: vec4f,
  @location(0) @interpolate(flat) col: vec4f,
  @location(1) share: f32,
};
fn turned(q: vec4f, p: vec3f) -> vec3f {
  let c = cross(q.xyz, p);
  return p + 2.0 * (q.w * c + cross(q.xyz, c));
}
fn corner(i: u32) -> vec3f { let k = index[i] * 6u; return vec3f(corners[k], corners[k + 1u], corners[k + 2u]); }
fn normal(i: u32) -> vec3f { let k = index[i] * 6u; return vec3f(corners[k + 3u], corners[k + 4u], corners[k + 5u]); }
fn seen(n: Node, i: u32) -> vec3f {
  let e = n.pos.xyz + turned(n.turn, corner(i) * 2.0 * n.half.xyz) - view.eye.xyz;
  return vec3f(dot(e, view.right.xyz), dot(e, view.up.xyz), dot(e, view.fwd.xyz));
}
fn shade(n: vec3f) -> f32 {
  return n.x * n.x * select(0.78, 0.62, n.x < 0.0) + n.y * n.y * select(1.00, 0.48, n.y < 0.0)
       + n.z * n.z * select(0.86, 0.70, n.z < 0.0);
}
@vertex fn vs(@builtin(vertex_index) i: u32, @builtin(instance_index) k: u32) -> Out {
  let n = nodes[k];
  let t = i - i % 3u;
  let z = vec3f(seen(n, t).z, seen(n, t + 1u).z, seen(n, t + 2u).z);
  let near = min(z.x, min(z.y, z.z));
  let far = max(z.x, max(z.y, z.z));
  let soft = n.half.w > 0.0;
  var o: Out;
  if (select(far > view.fwd.w, near < view.eye.w || near > view.fwd.w, soft)) {
    o.at = vec4f(0.0, 0.0, 0.0, 1.0);   // all three corners on one point: nothing
    return o;
  }
  let p = seen(n, i);
  o.at = vec4f(p.xy, view.eye.w, p.z);
  if (soft) {
    let m = turned(n.turn, normal(i) / max(n.half.xyz, vec3f(1e-6)));
    let l = length(m);
    let f = select(0.0, abs(dot(m, view.fwd.xyz)) / l, l > 0.0);
    o.col = vec4f(n.col.rgb, n.half.w - 1.0);
    o.share = n.pos.w * f * sqrt(f) * n.col.a * p.z;   // see soft
  } else {
    o.col = vec4f(n.col.rgb * shade(turned(n.turn, normal(t))), n.col.a);
  }
  return o;
}
// What a solid lets through is what the surface was cleared to.
@fragment fn solid(o: Out) -> @location(0) vec4f {
  let a = clamp(o.col.a, 0.0, 1.0);
  return vec4f(mix(view.behind.rgb, clamp(o.col.rgb, vec3f(0.0), vec3f(1.0)), a), a);
}
// Smoke covers by its share, a glow by nothing: one blend adds the one and
// lays the other over. Times w a corner, and here times 1 / w: linear on the screen.
@fragment fn soft(o: Out) -> @location(0) vec4f {
  let s = o.share * o.at.w;
  let a = select(s, min(s, 1.0), o.col.a > 0.0);
  return vec4f(o.col.rgb * a, o.col.a * a);
}
`;
function say(g, v) { g.state = v; if (g.at) Atomics.store(heap().i, g.at >> 2, v); }
function ready(g) { g.views = {}; say(g, ++g.n); }
// None, or none for now: one that was here is asked for again.
function none(g, why) {
  const more = g.n && g.tries < 2;
  say(g, more ? 0 : -1);
  console.warn('[etcs] the 3D scene is drawn on the CPU' + (more ? ' for now: ' : ': ') + why);
  if (more) setTimeout(() => { if (g.at) ask(g); }, 1000 << g.tries++);
}
function named(a) { const i = a.info || {}; return [i.vendor, i.architecture, i.description].filter(Boolean).join(' ') || 'unnamed'; }
function soft(a) {
  return !!(a.isFallbackAdapter || (a.info && a.info.isFallbackAdapter))
      || /swiftshader|llvmpipe|lavapipe|basic render|software/i.test(named(a));
}
async function ask(g) {
  try {
    if (!navigator.gpu)
      return none(g, window.isSecureContext ? 'this browser has no WebGPU' : 'browsers give WebGPU to https and localhost only');
    // The first answer may be the browser's own software while a real one is
    // there for the asking.
    let a = await navigator.gpu.requestAdapter();
    if (!a || soft(a)) a = await navigator.gpu.requestAdapter({ powerPreference: 'high-performance' }) || a;
    if (!a) return none(g, 'the browser offers no GPU here (see chrome://gpu)');
    if (soft(a)) return none(g, 'the only GPU offered is a software one, ' + named(a));
    const d = await a.requestDevice();
    d.lost.then((why) => lost(g, d, why.message));
    d.onuncapturederror = (e) => { console.warn('[etcs] ' + e.error.message); d.destroy(); };
    const pipes = await build(d);
    if (!g.at) return d.destroy();
    g.d = d;
    g.pipes = pipes;
    ready(g);
    console.info('[etcs] the 3D scene is drawn on the GPU: ' + named(a));
  } catch (e) { none(g, 'the GPU was refused, ' + e); }
}
function lost(g, d, why) {
  if (g.d !== d) return;
  g.d = null;
  g.views = {};
  if (g.at) none(g, 'the GPU was lost, ' + why);
}
async function build(d) {
  const module = d.createShaderModule({ code: WGSL });
  const buffer = (binding, type, visibility = GPUShaderStage.VERTEX) => ({ binding, visibility, buffer: { type } });
  const scene = d.createBindGroupLayout({ entries: [
    buffer(0, 'uniform', GPUShaderStage.VERTEX | GPUShaderStage.FRAGMENT), buffer(1, 'read-only-storage') ] });
  const mesh = d.createBindGroupLayout({ entries: [ buffer(0, 'read-only-storage'), buffer(1, 'read-only-storage') ] });
  const layout = d.createPipelineLayout({ bindGroupLayouts: [ scene, mesh ] });
  const format = navigator.gpu.getPreferredCanvasFormat();
  // Over a solid that lets the back through, light shows as much as it does.
  const blend = { color: { srcFactor: 'dst-alpha', dstFactor: 'one-minus-src-alpha', operation: 'add' },
                  alpha: { srcFactor: 'zero', dstFactor: 'one', operation: 'add' } };
  const pipe = (entryPoint) => d.createRenderPipelineAsync({
    layout,
    vertex: { module, entryPoint: 'vs' },
    fragment: { module, entryPoint, targets: [ entryPoint === 'solid' ? { format } : { format, blend } ] },
    primitive: { topology: 'triangle-list', cullMode: 'none' },
    depthStencil: { format: 'depth32float', depthWriteEnabled: entryPoint === 'solid', depthCompare: 'greater' } });
  const kinds = await Promise.all([ pipe('solid'), pipe('soft') ]);
  const flat = await buildFlat(d, format);
  return { scene, mesh, format, kinds, flat };
}
async function buildFlat(d, format) {
  const module = d.createShaderModule({ code: FLAT });
  const size = d.createBindGroupLayout({ entries: [
    { binding: 0, visibility: GPUShaderStage.VERTEX, buffer: { type: 'uniform' } } ] });
  const picture = d.createBindGroupLayout({ entries: [
    { binding: 0, visibility: GPUShaderStage.FRAGMENT, texture: { sampleType: 'float' } } ] });
  const over = { color: { srcFactor: 'src-alpha', dstFactor: 'one-minus-src-alpha', operation: 'add' },
                 alpha: { srcFactor: 'one', dstFactor: 'one-minus-src-alpha', operation: 'add' } };
  // One FlatShape an instance.
  const shape = { arrayStride: 36, stepMode: 'instance', attributes: [
    { shaderLocation: 0, offset: 0, format: 'sint32x4' }, { shaderLocation: 1, offset: 16, format: 'sint32x2' },
    { shaderLocation: 2, offset: 28, format: 'unorm8x4' }, { shaderLocation: 3, offset: 32, format: 'float32' } ] };
  const pipe = (entryPoint, bindGroupLayouts) => d.createRenderPipelineAsync({
    layout: d.createPipelineLayout({ bindGroupLayouts }),
    vertex: { module, entryPoint: 'vs', buffers: [ shape ] },
    fragment: { module, entryPoint, targets: [ { format, blend: over } ] },
    primitive: { topology: 'triangle-list', cullMode: 'none' } });
  const kinds = await Promise.all([ pipe('solid', [ size ]), pipe('pictured', [ size, picture ]) ]);
  return { size, picture, kinds };
}
// hdr, int32 each: instance, its number, surface, w, h, shapes, shape count,
//   uploads, upload count, staged bytes, gone, gone count, the clear colour (4 floats)
// uploads: 8 each -- picture, its w, its h, x, y, w, h, where in the staged bytes
function flat(hdr) {
  const I = heap().i, F = heap().f, h = hdr >> 2;
  const g = all[I[h]];
  if (!g || !g.d || g.state !== I[h + 1]) return null;
  const d = g.d;
  try {
    const w = I[h + 3], tall = I[h + 4], key = 'flat' + I[h + 2];
    let v = g.views[key];
    if (!v) {
      const canvas = new OffscreenCanvas(w, tall), ctx = canvas.getContext('webgpu');
      ctx.configure({ device: d, format: g.pipes.format, alphaMode: 'opaque' });
      const size = d.createBuffer({ size: 16, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST });
      v = g.views[key] = { canvas, ctx, size, pictures: {}, shapes: null,
        bind: d.createBindGroup({ layout: g.pipes.flat.size, entries: [ { binding: 0, resource: { buffer: size } } ] }) };
    }
    if (v.canvas.width !== w) v.canvas.width = w;
    if (v.canvas.height !== tall) v.canvas.height = tall;
    d.queue.writeBuffer(v.size, 0, new Float32Array([ w, tall, 0, 0 ]));
    for (let n = I[h + 10] >> 2, end = n + I[h + 11]; n < end; ++n) {
      const p = v.pictures[I[n]];
      if (p) { p.texture.destroy(); delete v.pictures[I[n]]; }
    }
    // slice: the heap is shared, and WebGPU reads no shared memory.
    const bytes = new Uint8Array(HEAPU8.buffer), staged = I[h + 9] >>> 0;
    for (let u = I[h + 7] >> 2, end = u + I[h + 8] * 8; u < end; u += 8) {
      const [ number, pw, ph, x, y, cw, ch, at ] = I.slice(u, u + 8);
      let p = v.pictures[number];
      if (!p || p.w !== pw || p.h !== ph) {
        if (p) p.texture.destroy();
        const texture = d.createTexture({ size: [ pw, ph ], format: 'rgba8unorm',
                                          usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST });
        p = v.pictures[number] = { texture, w: pw, h: ph,
          bind: d.createBindGroup({ layout: g.pipes.flat.picture, entries: [ { binding: 0, resource: texture.createView() } ] }) };
      }
      d.queue.writeTexture({ texture: p.texture, origin: [ x, y ] }, bytes.slice(staged + at, staged + at + cw * ch * 4),
                           { bytesPerRow: cw * 4, rowsPerImage: ch }, [ cw, ch ]);
    }
    const count = I[h + 6], s = I[h + 5] >> 2;
    if (!v.shapes || v.shapes.size < count * 36) {
      if (v.shapes) v.shapes.destroy();
      v.shapes = d.createBuffer({ size: Math.max(count, 64) * 72, usage: GPUBufferUsage.VERTEX | GPUBufferUsage.COPY_DST });
    }
    d.queue.writeBuffer(v.shapes, 0, I.slice(s, s + count * 9));
    const enc = d.createCommandEncoder();
    const pass = enc.beginRenderPass({
      colorAttachments: [ { view: v.ctx.getCurrentTexture().createView(), loadOp: 'clear', storeOp: 'store',
                            clearValue: [ F[h + 12], F[h + 13], F[h + 14], 1 ] } ] });
    pass.setVertexBuffer(0, v.shapes);
    // A run of one picture, or of colour, is one draw. 6th of a shape: its picture.
    for (let i = 0, kind = -1; i < count;) {
      const number = I[s + i * 9 + 6];
      let n = 1;
      while (i + n < count && I[s + (i + n) * 9 + 6] === number) ++n;
      const p = number ? v.pictures[number] : null;
      if (!number || p) {
        if (kind !== (number ? 1 : 0)) {
          pass.setPipeline(g.pipes.flat.kinds[kind = number ? 1 : 0]);
          pass.setBindGroup(0, v.bind);
        }
        if (p) pass.setBindGroup(1, p.bind);
        pass.draw(6, n, 0, i);
      }
      i += n;
    }
    pass.end();
    d.queue.submit([ enc.finish() ]);
    return v.canvas;
  } catch (e) { console.warn('[etcs] a GPU frame failed: ' + e); d.destroy(); return null; }
}
function filled(d, usage, data) {
  const b = d.createBuffer({ size: Math.max(data.byteLength, 16), usage: usage | GPUBufferUsage.COPY_DST });
  d.queue.writeBuffer(b, 0, data);
  return b;
}
// hdr, int32 each: instance, its number, surface, w, h, view, nodes, node count,
//   runs, run count, meshes, mesh count
// view: 24 floats, the shader's View. nodes: 16 floats each
// runs: 4 each -- mesh slot, 0 solid or 1 soft, first node, count
// meshes, the ones that changed: 5 each -- slot, floats, their address, indices, their address
function draw(hdr) {
  const I = heap().i, F = heap().f, h = hdr >> 2;
  const g = all[I[h]];
  if (!g || !g.d || g.state !== I[h + 1]) return null;
  const d = g.d;
  try {
    const w = I[h + 3], tall = I[h + 4];
    let v = g.views[I[h + 2]];
    if (!v) {
      const canvas = new OffscreenCanvas(w, tall), ctx = canvas.getContext('webgpu');
      ctx.configure({ device: d, format: g.pipes.format, alphaMode: 'opaque' });
      v = g.views[I[h + 2]] = { canvas, ctx, mesh: {}, depth: null, nodes: null, bind: null,
        view: d.createBuffer({ size: 96, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST }) };
    }
    if (v.canvas.width !== w) v.canvas.width = w;
    if (v.canvas.height !== tall) v.canvas.height = tall;
    if (!v.depth || v.depth.width !== w || v.depth.height !== tall) {
      if (v.depth) v.depth.destroy();
      v.depth = d.createTexture({ size: [ w, tall ], format: 'depth32float', usage: GPUTextureUsage.RENDER_ATTACHMENT });
    }
    // slice: the heap is shared, and WebGPU reads no shared memory.
    for (let m = I[h + 10] >> 2, end = m + I[h + 11] * 5; m < end; m += 5) {
      const old = v.mesh[I[m]];
      if (old) for (const b of old.buffers) b.destroy();
      if (!I[m + 3]) { delete v.mesh[I[m]]; continue; }
      const f = I[m + 2] >> 2, x = I[m + 4] >> 2;
      const buffers = [ filled(d, GPUBufferUsage.STORAGE, F.slice(f, f + I[m + 1])),
                        filled(d, GPUBufferUsage.STORAGE, I.slice(x, x + I[m + 3])) ];
      v.mesh[I[m]] = { buffers, corners: I[m + 3], bind: d.createBindGroup({ layout: g.pipes.mesh,
        entries: buffers.map((buffer, binding) => ({ binding, resource: { buffer } })) }) };
    }
    const count = I[h + 7], n = I[h + 6] >> 2, at = I[h + 5] >> 2;
    if (!v.nodes || v.nodes.size < count * 64) {
      if (v.nodes) v.nodes.destroy();
      v.nodes = d.createBuffer({ size: Math.max(count, 64) * 128, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST });
      v.bind = d.createBindGroup({ layout: g.pipes.scene, entries: [ { binding: 0, resource: { buffer: v.view } },
                                                                     { binding: 1, resource: { buffer: v.nodes } } ] });
    }
    d.queue.writeBuffer(v.view, 0, F.slice(at, at + 24));
    d.queue.writeBuffer(v.nodes, 0, F.slice(n, n + count * 16));
    const enc = d.createCommandEncoder();
    const pass = enc.beginRenderPass({
      colorAttachments: [ { view: v.ctx.getCurrentTexture().createView(), loadOp: 'clear', storeOp: 'store',
                            clearValue: [ F[at + 16], F[at + 17], F[at + 18], 1 ] } ],
      depthStencilAttachment: { view: v.depth.createView(), depthClearValue: 0, depthLoadOp: 'clear', depthStoreOp: 'discard' } });
    pass.setBindGroup(0, v.bind);
    for (let r = I[h + 8] >> 2, end = r + I[h + 9] * 4, kind = -1; r < end; r += 4) {
      const m = v.mesh[I[r]];
      if (!m) continue;
      if (kind !== I[r + 1]) pass.setPipeline(g.pipes.kinds[kind = I[r + 1]]);
      pass.setBindGroup(1, m.bind);
      pass.draw(m.corners, I[r + 3], 0, I[r + 2]);
    }
    pass.end();
    d.queue.submit([ enc.finish() ]);
    return v.canvas;
  } catch (e) { console.warn('[etcs] a GPU frame failed: ' + e); d.destroy(); return null; }
}
return {
  draw,
  flat,
  ask: (at) => ask(all[at] = { at, n: 0, state: 0, tries: 0, d: null, views: {} }),
  close: (at) => { const g = all[at]; if (!g) return; delete all[at]; g.at = 0; if (g.d) g.d.destroy(); },
  again: (at) => { const g = all[at]; if (g && g.d) ready(g); },
  drop: (at, id) => {
    const g = all[at];
    if (!g) return;
    const v = g.views[id], f = g.views['flat' + id];
    delete g.views[id];
    delete g.views['flat' + id];
    if (v) {
      for (const m of Object.values(v.mesh)) for (const b of m.buffers) b.destroy();
      for (const b of [ v.depth, v.nodes, v.view ]) if (b) b.destroy();
    }
    if (f) {
      for (const p of Object.values(f.pictures)) p.texture.destroy();
      for (const b of [ f.shapes, f.size ]) if (b) b.destroy();
    }
  },
};
)JS";

// Once a page. Every entry below that can be the first calls it.
static inline void rp_webgpu_install()
{
    MAIN_THREAD_EM_ASM({
        if (Module.etcsGpu) return;
        // Asked for at each use: memory that grew is another buffer.
        Module.etcsHeap = function() {
            return ({ i: new Int32Array(HEAPU8.buffer), f: new Float32Array(HEAPU8.buffer) });
        };
        Module.etcsGpu = new Function('Module', UTF8ToString($0))(Module);
    }, RP_WEBGPU_JS);
}

/*
 * One surface's scenes, packed for the page. Meshes are kept on the device by
 * slot and sent when they changed; the rows go every frame.
 *
 * The surface's frame thread only, and what Pack returns points into this, so
 * it stands still until the page has drawn.
 */
class WebGpuScenes
{
public:
    const int32_t* Pack(const DeviceScene& scene, const float behind[4], int32_t instance, int32_t number, int32_t surface)
    {
        if (number != m_number) { m_number = number; m_slots.clear(); }   // another device, with nothing on it
        ++m_frame;
        m_geometry.clear(); m_runs.clear(); m_meshes.clear();

        ETCS::RID last = 0;
        int32_t slot = -1;
        for (size_t i = 0; i < scene.nodes.size(); ++i)
        {
            if (slot < 0 || scene.meshes[i] != last) { last = scene.meshes[i]; slot = slotOf(last); }
            const int32_t kind = scene.nodes[i].soft > 0.0f ? 1 : 0;
            const size_t n = m_runs.size();
            if (n && m_runs[n - 4] == slot && m_runs[n - 3] == kind) ++m_runs[n - 1];
            else m_runs.insert(m_runs.end(), { slot, kind, static_cast<int32_t>(i), 1 });
        }
        // A mesh that is gone leaves the device. Its slot is not used again.
        for (auto it = m_slots.begin(); it != m_slots.end();)
        {
            if (it->second.frame == m_frame || render_resolve<Mesh>(it->first)) { ++it; continue; }
            m_meshes.insert(m_meshes.end(), { it->second.slot, 0, 0, 0, 0 });
            it = m_slots.erase(it);
        }

        ::std::memcpy(m_view, &scene.view, sizeof scene.view);
        ::std::memcpy(m_view + 20, behind, sizeof(float) * 4);
        const int32_t hdr[12] = { instance, number, surface, static_cast<int32_t>(scene.w), static_cast<int32_t>(scene.h),
            address(m_view), address(scene.nodes.data()), static_cast<int32_t>(scene.nodes.size()),
            address(m_runs.data()), static_cast<int32_t>(m_runs.size() / 4),
            address(m_meshes.data()), static_cast<int32_t>(m_meshes.size() / 5) };
        ::std::memcpy(m_header, hdr, sizeof hdr);
        return m_header;
    }

    // One flat frame's header. Points into `scene`, which stands until the page
    // has drawn.
    const int32_t* PackFlat(const FlatScene& scene, const float clear[4], int32_t instance, int32_t number, int32_t surface)
    {
        const int32_t hdr[12] = { instance, number, surface, static_cast<int32_t>(scene.width()), static_cast<int32_t>(scene.height()),
            address(scene.shapes.data()), static_cast<int32_t>(scene.shapes.size()),
            address(scene.uploads.data()), static_cast<int32_t>(scene.uploads.size()), address(scene.staged.data()),
            address(scene.gone.data()), static_cast<int32_t>(scene.gone.size()) };
        ::std::memcpy(m_flat, hdr, sizeof hdr);
        ::std::memcpy(m_flat + 12, clear, sizeof(float) * 4);
        return m_flat;
    }

private:
    struct Slot { int32_t slot = 0; uint64_t version = 0, frame = 0; };
    struct Geometry { ::std::vector<float> vertices; ::std::vector<uint32_t> indices; };

    static int32_t address(const void* p) { return static_cast<int32_t>(reinterpret_cast<uintptr_t>(p)); }

    int32_t slotOf(ETCS::RID rid)
    {
        const auto [it, fresh] = m_slots.try_emplace(rid);
        Slot& s = it->second;
        if (fresh) s.slot = m_next++;
        if (s.frame == m_frame) return s.slot;
        s.frame = m_frame;
        Geometry g;
        if (rid == 0) { if (!fresh) return s.slot; Mesh::unitBox(g.vertices, g.indices); }
        else
        {
            const ETCS::Held<Mesh> mesh = render_held<Mesh>(rid);
            if (!mesh) return s.slot;
            const auto held = mesh->Hold();
            if (!fresh && s.version == mesh->Version()) return s.slot;
            s.version = mesh->Version();
            g.vertices = mesh->Vertices(); g.indices = mesh->Indices();
        }
        m_meshes.insert(m_meshes.end(), { s.slot, static_cast<int32_t>(g.vertices.size()), address(g.vertices.data()),
                                          static_cast<int32_t>(g.indices.size()), address(g.indices.data()) });
        m_geometry.push_back(::std::move(g));   // its bytes stay where they are
        return s.slot;
    }

    ::std::unordered_map<ETCS::RID, Slot> m_slots;
    int32_t  m_next = 1, m_number = 0;
    uint64_t m_frame = 0;
    // Kept between frames, so a steady one allocates nothing.
    ::std::vector<Geometry> m_geometry;
    ::std::vector<int32_t>  m_runs, m_meshes;
    float   m_view[24] = {};
    int32_t m_header[12] = {};
    int32_t m_flat[16] = {};
};

#endif // __EMSCRIPTEN__
#endif // RENDERPROVIDER_WEBGPU_H__
