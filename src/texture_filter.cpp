// NativeXRenderer - see texture_filter.h.

#include "texture_filter.h"

#include "glsl.h"

#include <rex/logging/log_category.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

namespace native_x_renderer {

using namespace Diligent;

namespace {

// Places closer than this are the same: a bilinear filter's fraction has 8 bits.
constexpr double kSamePlace = 1.0 / 512.0;

// What one axis contributes of a read: a texel (aligned: from the texel the pixel's center is in) or a place.
struct Part {
  double place;
  double weight;
};

double Fraction(double value) { return value - std::floor(value); }

// A read at `offset` along the axis, as the texels it weighs.
std::vector<Part> PartsOf(double offset, const FilterAxis& axis) {
  if (!axis.aligned()) return {{offset, 1.0}};
  double at = Fraction(axis.ratio * 0.5) + offset;
  if (!axis.linear) return {{std::floor(at), 1.0}};
  at -= 0.5;
  double texel = std::floor(at), fraction = at - texel;
  if (fraction < kSamePlace) return {{texel, 1.0}};
  if (fraction > 1.0 - kSamePlace) return {{texel + 1.0, 1.0}};
  return {{texel, 1.0 - fraction}, {texel + 1.0, fraction}};
}

// The offset of a place between texels (PartsOf's) from the pixel's center.
double OffsetOf(double place, const FilterAxis& axis) {
  return axis.aligned() ? place + 0.5 - Fraction(axis.ratio * 0.5) : place;
}

struct Row {
  double y = 0.0;
  std::vector<Part> parts;  // by place
};

constexpr const char* kVertexShader = R"(#version 450
layout(location = 0) out vec2 v_uv;
void main() {
  vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
  v_uv = vec2(p.x, 1.0 - p.y);
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

struct Constants {
  float size[4];  // the texture's, and 1 / it
  float taps[TextureFilter::kMaxTaps][4];
};

RefCntAutoPtr<IShader> CreateShader(IRenderDevice* device, SHADER_TYPE type, const std::vector<uint32_t>& spirv,
                                    const char* name) {
  RefCntAutoPtr<IShader> shader;
  if (spirv.empty()) return shader;
  ShaderCreateInfo info;
  info.Desc.Name = name;
  info.Desc.ShaderType = type;
  info.Desc.UseCombinedTextureSamplers = true;
  info.ByteCode = spirv.data();
  info.ByteCodeSize = spirv.size() * sizeof(uint32_t);
  device->CreateShader(info, &shader);
  return shader;
}

}  // namespace

bool FilterAxis::aligned() const { return std::abs(ratio - std::round(ratio)) < 1e-6 && ratio > 0.5; }

std::vector<FilterTap> MergeFilterTaps(std::span<const FilterTap> taps, const FilterAxis& x, const FilterAxis& y) {
  // What each texel weighs, in rows. Along an axis that is not aligned the reads stay where they are.
  std::vector<Row> rows;
  for (const FilterTap& tap : taps) {
    if (!(tap.weight >= 0.0) || !std::isfinite(tap.weight) || !std::isfinite(tap.x) || !std::isfinite(tap.y)) return {};
    if (tap.weight == 0.0) continue;
    for (const Part& part_y : PartsOf(tap.y, y)) {
      auto row = std::find_if(rows.begin(), rows.end(),
                              [&](const Row& r) { return std::abs(r.y - part_y.place) < kSamePlace; });
      if (row == rows.end()) row = rows.insert(rows.end(), Row{part_y.place, {}});
      for (const Part& part_x : PartsOf(tap.x, x)) {
        const double weight = tap.weight * part_x.weight * part_y.weight;
        auto part = std::find_if(row->parts.begin(), row->parts.end(),
                                 [&](const Part& p) { return std::abs(p.place - part_x.place) < kSamePlace; });
        if (part == row->parts.end()) {
          row->parts.push_back({part_x.place, weight});
        } else {
          part->weight += weight;
        }
      }
    }
  }
  std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.y < b.y; });
  // Two neighbors of a row with one read between them.
  for (Row& row : rows) {
    std::sort(row.parts.begin(), row.parts.end(), [](const Part& a, const Part& b) { return a.place < b.place; });
    if (!x.aligned()) continue;
    std::vector<Part> merged;
    for (size_t i = 0; i < row.parts.size(); ++i) {
      Part part = row.parts[i];
      if (i + 1 < row.parts.size() && row.parts[i + 1].place - part.place == 1.0) {
        const double weight = part.weight + row.parts[i + 1].weight;
        part = {part.place + row.parts[i + 1].weight / weight, weight};
        ++i;
      }
      merged.push_back(part);
    }
    row.parts = std::move(merged);
  }
  // And two neighboring rows whose reads are at the same places and in the same proportion.
  std::vector<FilterTap> result;
  for (size_t i = 0; i < rows.size(); ++i) {
    const Row& row = rows[i];
    double at = row.y, factor = 1.0;
    if (y.aligned() && i + 1 < rows.size() && rows[i + 1].y - row.y == 1.0 &&
        rows[i + 1].parts.size() == row.parts.size()) {
      const Row& next = rows[i + 1];
      const double ratio = next.parts[0].weight / row.parts[0].weight;
      bool same = true;
      for (size_t k = 0; k < row.parts.size(); ++k) {
        same = same && std::abs(next.parts[k].place - row.parts[k].place) < kSamePlace &&
               std::abs(next.parts[k].weight - ratio * row.parts[k].weight) <= 1e-4 * next.parts[k].weight;
      }
      if (same) {
        factor = 1.0 + ratio;
        at = row.y + ratio / factor;
        ++i;
      }
    }
    for (const Part& part : row.parts) result.push_back({OffsetOf(part.place, x), OffsetOf(at, y), part.weight * factor});
  }
  return result;
}

bool TextureFilter::Initialize(IRenderDevice* device) {
  device_ = device;
  vertex_shader_ = CreateShader(device, SHADER_TYPE_VERTEX,
                                CompileGlsl(GlslStage::kVertex, kVertexShader, "texture filter vs"),
                                "NativeXRenderer texture filter VS");
  BufferDesc constants;
  constants.Name = "NativeXRenderer texture filter constants";
  constants.Size = sizeof(Constants);
  constants.Usage = USAGE_DYNAMIC;
  constants.BindFlags = BIND_UNIFORM_BUFFER;
  constants.CPUAccessFlags = CPU_ACCESS_WRITE;
  device->CreateBuffer(constants, nullptr, &constants_);
  return vertex_shader_ && constants_;
}

TextureFilter::Pipeline TextureFilter::Create(const Pass& pass, TEXTURE_FORMAT target_format) {
  std::string body = R"(#version 450
layout(set = 0, binding = 0) uniform sampler2D source;
layout(set = 0, binding = 1) uniform FilterConstants {
  vec4 size;
  vec4 taps[8];
};
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 color;
vec4 Read(vec2 center, vec4 tap) {
  vec2 at = center + tap.xy;
)";
  if (pass.nearest_x) body += "  at.x = floor(at.x) + 0.5;\n";
  if (pass.nearest_y) body += "  at.y = floor(at.y) + 0.5;\n";
  body += "  return textureLod(source, at * size.zw, 0.0) * tap.z;\n}\nvoid main() {\n  vec2 center = v_uv * size.xy;\n";
  for (uint32_t i = 0; i < pass.tap_count; ++i) {
    body += (i ? "  c += Read(center, taps[" : "  vec4 c = Read(center, taps[") + std::to_string(i) + "]);\n";
  }
  body += "  color = c.";
  for (uint32_t i = 0; i < 4; ++i) body += "rgba"[(pass.swizzle >> (3 * i)) & 3];
  body += pass.alpha_zero ? ";\n  color.a = 0.0;\n}\n" : ";\n}\n";

  Pipeline pipeline;
  RefCntAutoPtr<IShader> pixel_shader =
      CreateShader(device_, SHADER_TYPE_PIXEL, CompileGlsl(GlslStage::kPixel, body, "texture filter ps"),
                   "NativeXRenderer texture filter PS");
  if (!pixel_shader) return pipeline;
  GraphicsPipelineStateCreateInfo info;
  info.PSODesc.Name = "NativeXRenderer texture filter";
  info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
  info.GraphicsPipeline.NumRenderTargets = 1;
  info.GraphicsPipeline.RTVFormats[0] = target_format;
  info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
  info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
  info.pVS = vertex_shader_;
  info.pPS = pixel_shader;
  ShaderResourceVariableDesc variables[] = {
      {SHADER_TYPE_PIXEL, "source", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
  };
  SamplerDesc linear;
  linear.MinFilter = linear.MagFilter = FILTER_TYPE_LINEAR;
  linear.MipFilter = FILTER_TYPE_POINT;
  linear.AddressU = linear.AddressV = linear.AddressW = TEXTURE_ADDRESS_CLAMP;
  ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "source", linear}};
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
  info.PSODesc.ResourceLayout.Variables = variables;
  info.PSODesc.ResourceLayout.NumVariables = 1;
  info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = 1;
  device_->CreateGraphicsPipelineState(info, &pipeline.pso);
  if (!pipeline.pso) return pipeline;
  if (auto* variable = pipeline.pso->GetStaticVariableByName(SHADER_TYPE_PIXEL, "FilterConstants")) {
    variable->Set(constants_);
  }
  pipeline.pso->CreateShaderResourceBinding(&pipeline.srb, true);
  return pipeline;
}

bool TextureFilter::Prepare(Pass& pass, TEXTURE_FORMAT target_format) {
  if (!device_ || !pass.source || !pass.tap_count || pass.tap_count > kMaxTaps) return false;
  const Key key{target_format, pass.tap_count,
                (pass.nearest_x ? 1u : 0u) | (pass.nearest_y ? 2u : 0u) | (pass.alpha_zero ? 4u : 0u), pass.swizzle};
  auto it = pipelines_.find(key);
  if (it == pipelines_.end()) {
    it = pipelines_.emplace(key, Create(pass, target_format)).first;
    if (!it->second.srb) {
      REXLOG_ERROR("[native_x_renderer] texture filter: no pipeline for {} reads (D-next-14)", pass.tap_count);
    }
  }
  pass.pipeline = &it->second;
  return it->second.srb != nullptr;
}

void TextureFilter::Draw(IDeviceContext* context, const Pass& pass, ITextureView* target, uint32_t width,
                         uint32_t height) {
  if (!pass.pipeline || !pass.pipeline->srb || !target) return;
  const Pipeline& pipeline = *pass.pipeline;
  void* data = nullptr;
  context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
  Constants c{};
  c.size[0] = float(pass.width);
  c.size[1] = float(pass.height);
  c.size[2] = 1.0f / float(pass.width);
  c.size[3] = 1.0f / float(pass.height);
  for (uint32_t i = 0; i < pass.tap_count; ++i) {
    c.taps[i][0] = float(pass.taps[i].x);
    c.taps[i][1] = float(pass.taps[i].y);
    c.taps[i][2] = float(pass.taps[i].weight);
  }
  std::memcpy(data, &c, sizeof(c));
  context->UnmapBuffer(constants_, MAP_WRITE);
  pipeline.srb->GetVariableByName(SHADER_TYPE_PIXEL, "source")->Set(pass.source);
  context->SetRenderTargets(1, &target, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Viewport viewport;
  viewport.Width = float(width);
  viewport.Height = float(height);
  viewport.MaxDepth = 1.0f;
  context->SetViewports(1, &viewport, 0, 0);
  context->SetPipelineState(pipeline.pso);
  context->CommitShaderResources(pipeline.srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs draw;
  draw.NumVertices = 3;
  context->Draw(draw);
}

}  // namespace native_x_renderer
