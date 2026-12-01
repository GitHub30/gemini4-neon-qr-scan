/**
 * Hardened Optional WebGPU Compute Shader Preprocessor (RGBA32 -> Gray8 luma conversion).
 * Fixes H-3: deduplicated init(), async pipeline validation via error scopes, guaranteed unmap() in finally,
 * and full GPU buffer cleanup on failure or device loss.
 */

const WGSL_RGBA_TO_GRAY = /* wgsl */ `
struct Params {
  width : u32,
  height : u32,
  total_u32_out : u32,
  _pad : u32,
};

@group(0) @binding(0) var<uniform> params : Params;
@group(0) @binding(1) var<storage, read> rgba_in : array<u32>;
@group(0) @binding(2) var<storage, read_write> gray_out : array<u32>;

fn luma_u8(packed : u32) -> u32 {
  let r = packed & 255u;
  let g = (packed >> 8u) & 255u;
  let b = (packed >> 16u) & 255u;
  return (77u * r + 150u * g + 29u * b + 128u) >> 8u;
}

@compute @workgroup_size(64)
fn main(@builtin(global_invocation_id) gid : vec3<u32>) {
  let idx = gid.x;
  if (idx >= params.total_u32_out) {
    return;
  }
  let base = idx * 4u;
  let n_px = params.width * params.height;
  var out_word : u32 = 0u;
  for (var k : u32 = 0u; k < 4u; k = k + 1u) {
    let p = base + k;
    if (p < n_px) {
      let y = luma_u8(rgba_in[p]);
      out_word = out_word | (y << (k * 8u));
    }
  }
  gray_out[idx] = out_word;
}
`;

export class WebGpuGrayPreprocessor {
  constructor() {
    this.device = null;
    this.pipeline = null;
    this.ready = false;
    this.failed = false;
    this._initPromise = null;
    this.capPixels = 0;
    this.uniformBuf = null;
    this.inBuf = null;
    this.outBuf = null;
    this.readBuf = null;
    this.bindGroup = null;
  }

  destroy() {
    for (const buf of [this.uniformBuf, this.inBuf, this.outBuf, this.readBuf]) {
      if (buf) {
        try {
          buf.destroy();
        } catch {
          // Ignore
        }
      }
    }
    this.uniformBuf = null;
    this.inBuf = null;
    this.outBuf = null;
    this.readBuf = null;
    this.bindGroup = null;
    this.capPixels = 0;
    this.ready = false;
    if (this.device) {
      try {
        this.device.destroy();
      } catch {
        // Ignore
      }
      this.device = null;
    }
  }

  async init() {
    if (this.ready) return true;
    if (this.failed || typeof navigator === "undefined" || !navigator.gpu) {
      this.failed = true;
      return false;
    }
    if (this._initPromise) return this._initPromise;

    this._initPromise = (async () => {
      try {
        const adapter = await navigator.gpu.requestAdapter({ powerPreference: "high-performance" });
        if (!adapter) {
          this.failed = true;
          return false;
        }
        const dev = await adapter.requestDevice();
        this.device = dev;
        dev.lost.then(() => {
          this.failed = true;
          this.destroy();
        });
        dev.addEventListener("uncapturederror", () => {
          this.failed = true;
          this.destroy();
        });

        dev.pushErrorScope("validation");
        const mod = dev.createShaderModule({ code: WGSL_RGBA_TO_GRAY });
        const pipe = await dev.createComputePipelineAsync({
          layout: "auto",
          compute: { module: mod, entryPoint: "main" },
        });
        const ubuf = dev.createBuffer({
          size: 16,
          usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST,
        });
        const err = await dev.popErrorScope();
        if (err) {
          this.failed = true;
          this.destroy();
          return false;
        }
        this.pipeline = pipe;
        this.uniformBuf = ubuf;
        this.ready = true;
        return true;
      } catch {
        this.failed = true;
        this.destroy();
        return false;
      } finally {
        this._initPromise = null;
      }
    })();

    return this._initPromise;
  }

  _ensureBuffers(numPixels) {
    if (numPixels <= this.capPixels && this.inBuf && this.outBuf && this.readBuf) {
      return;
    }
    for (const buf of [this.inBuf, this.outBuf, this.readBuf]) {
      if (buf) buf.destroy();
    }

    const alignedPixels = Math.ceil(numPixels / 4) * 4;
    const inBytes = alignedPixels * 4;
    const outBytes = alignedPixels;
    this.capPixels = alignedPixels;

    this.inBuf = this.device.createBuffer({
      size: inBytes,
      usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST,
    });
    this.outBuf = this.device.createBuffer({
      size: outBytes,
      usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC,
    });
    this.readBuf = this.device.createBuffer({
      size: outBytes,
      usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ,
    });
    this.bindGroup = this.device.createBindGroup({
      layout: this.pipeline.getBindGroupLayout(0),
      entries: [
        { binding: 0, resource: { buffer: this.uniformBuf } },
        { binding: 1, resource: { buffer: this.inBuf } },
        { binding: 2, resource: { buffer: this.outBuf } },
      ],
    });
  }

  async rgbaToGray(rgbaBytes, width, height) {
    if (!this.ready || !this.device) return null;
    const numPixels = width * height;
    const outU32 = Math.ceil(numPixels / 4);
    const outBytes = outU32 * 4;
    let mapped = false;
    try {
      this.device.pushErrorScope("validation");
      this._ensureBuffers(numPixels);
      const u = new Uint32Array([width, height, outU32, 0]);
      this.device.queue.writeBuffer(this.uniformBuf, 0, u);
      this.device.queue.writeBuffer(this.inBuf, 0, rgbaBytes, 0, numPixels * 4);

      const enc = this.device.createCommandEncoder();
      const pass = enc.beginComputePass();
      pass.setPipeline(this.pipeline);
      pass.setBindGroup(0, this.bindGroup);
      pass.dispatchWorkgroups(Math.ceil(outU32 / 64));
      pass.end();
      enc.copyBufferToBuffer(this.outBuf, 0, this.readBuf, 0, outBytes);
      this.device.queue.submit([enc.finish()]);
      const err = await this.device.popErrorScope();
      if (err) {
        this.failed = true;
        this.destroy();
        return null;
      }

      await this.readBuf.mapAsync(GPUMapMode.READ, 0, outBytes);
      mapped = true;
      const view = new Uint8Array(this.readBuf.getMappedRange(0, outBytes));
      return view.slice(0, numPixels);
    } catch {
      this.failed = true;
      this.destroy();
      return null;
    } finally {
      if (mapped && this.readBuf) {
        try {
          this.readBuf.unmap();
        } catch {
          // Ignore
        }
      }
    }
  }
}
