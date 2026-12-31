// Pipelines made before a frame asks for them (gfx.h).
//
// A recipe is the text of a pipeline's description: the programs by their names, what they read with which sampler, the
// constants' values, the formats and the fixed state. The lists of them lie in the program. The workers of the program
// play a list through (backend/pool.h), so what they made is what the frame's code asks for later.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>

#include "gfx.h"

namespace bf::render::gfx {
namespace {

// A pipeline's description with memory of its own.
struct Description {
  struct Sampler {
    uint32_t stages = 0;
    std::string name;
    SamplerDesc desc;
  };
  bool compute = false, from_any_group = false;
  std::string programs[2];  // the vertex and the pixel program, or the compute program
  std::vector<Sampler> samplers;
  std::vector<std::pair<std::string, uint32_t>> constants;
  GraphicsPipelineDesc graphics;
};

// The words of a recipe, one after the other with a space between.
class Writer {
 public:
  std::string text;
  void name(const std::string& word) {
    if (!text.empty()) text += ' ';
    text += word.empty() ? "-" : word;
  }
  template <typename T>
  void number(const T& value) {
    char word[16];
    std::snprintf(word, sizeof(word), "%u", uint32_t(value));
    name(word);
  }
  void real(const float& value) {
    uint32_t bits;
    std::memcpy(&bits, &value, 4);
    number(bits);
  }
  template <typename T>
  void list(const std::vector<T>& all) {
    number(all.size());
  }
  // A last word only for a multisampled pass's pipeline, so that the recipes from before still read.
  void samples(const Uint32& count) {
    if (count > 1) number(count);
  }
  // And one for a compute program that may begin at any group.
  void any_group(const bool& on) {
    if (on) number(1u);
  }
  // The filters and the address modes in one number; after it the levels of detail when they are not the usual ones,
  // and how many texels an anisotropic one takes.
  void sampler(const SamplerDesc& s) {
    const SamplerDesc usual;
    const bool lod = s.MipLODBias != usual.MipLODBias || s.MinLOD != usual.MinLOD || s.MaxLOD != usual.MaxLOD;
    number(uint32_t(s.MinFilter) | uint32_t(s.MagFilter) << 3 | uint32_t(s.MipFilter) << 6 | uint32_t(s.AddressU) << 9 |
           uint32_t(s.AddressV) << 12 | uint32_t(s.AddressW) << 15 | uint32_t(lod) << 18);
    if (lod) real(s.MipLODBias), real(s.MinLOD), real(s.MaxLOD);
    if (s.MinFilter == FILTER_TYPE_ANISOTROPIC) number(s.MaxAnisotropy);
  }
};
class Reader {
 public:
  explicit Reader(const std::string& text) : at_(text.c_str()) {}
  bool good() const { return good_ && !*at_; }
  void name(std::string& word) {
    while (*at_ == ' ') ++at_;
    const char* const from = at_;
    while (*at_ && *at_ != ' ') ++at_;
    word.assign(from, at_);
    good_ = good_ && !word.empty();
    if (word == "-") word.clear();
  }
  template <typename T>
  void number(T& value) {
    std::string word;
    name(word);
    value = T(std::strtoul(word.c_str(), nullptr, 10));
  }
  void real(float& value) {
    uint32_t bits = 0;
    number(bits);
    std::memcpy(&value, &bits, 4);
  }
  template <typename T>
  void list(std::vector<T>& all) {
    uint32_t count = 0;
    number(count);
    good_ = good_ && count <= 64;
    all.resize(good_ ? count : 0);
  }
  void samples(Uint32& count) {
    if (*at_) number(count);
  }
  void any_group(bool& on) {
    if (*at_) number(on);
  }
  void sampler(SamplerDesc& s) {
    uint32_t bits = 0;
    number(bits);
    s.MinFilter = FILTER_TYPE(bits & 7), s.MagFilter = FILTER_TYPE(bits >> 3 & 7), s.MipFilter = FILTER_TYPE(bits >> 6 & 7);
    s.AddressU = TEXTURE_ADDRESS_MODE(bits >> 9 & 7), s.AddressV = TEXTURE_ADDRESS_MODE(bits >> 12 & 7);
    s.AddressW = TEXTURE_ADDRESS_MODE(bits >> 15 & 7);
    if (bits >> 18 & 1) real(s.MipLODBias), real(s.MinLOD), real(s.MaxLOD);
    if (s.MinFilter == FILTER_TYPE_ANISOTROPIC) number(s.MaxAnisotropy);
  }

 private:
  const char* at_;
  bool good_ = true;
};

// The one order of the words, for writing and for reading. An enum goes through its number.
template <typename Io, typename D>
void walk(Io& io, D& d) {
  io.number(d.compute);
  io.name(d.programs[0]);
  if (!d.compute) io.name(d.programs[1]);
  io.list(d.samplers);
  for (auto& s : d.samplers) {
    io.number(s.stages);
    io.name(s.name);
    io.sampler(s.desc);
  }
  io.list(d.constants);
  for (auto& [name, value] : d.constants) io.name(name), io.number(value);
  if (d.compute) return io.any_group(d.from_any_group);
  auto& g = d.graphics;
  io.number(g.NumRenderTargets);
  for (uint32_t i = 0; i < g.NumRenderTargets && i < kMaxRenderTargets; ++i) {
    auto& b = g.BlendDesc.RenderTargets[g.BlendDesc.IndependentBlendEnable ? i : 0];
    io.number(g.RTVFormats[i]);
    io.number(b.BlendEnable), io.number(b.RenderTargetWriteMask);
    if (!b.BlendEnable) continue;
    io.number(b.SrcBlend), io.number(b.DestBlend), io.number(b.BlendOp);
    io.number(b.SrcBlendAlpha), io.number(b.DestBlendAlpha), io.number(b.BlendOpAlpha);
  }
  io.number(g.DSVFormat);
  io.number(g.PrimitiveTopology);
  io.number(g.RasterizerDesc.CullMode), io.number(g.RasterizerDesc.FrontCounterClockwise);
  io.number(g.RasterizerDesc.DepthClipEnable);
  io.number(g.DepthStencilDesc.DepthEnable), io.number(g.DepthStencilDesc.DepthWriteEnable);
  io.number(g.DepthStencilDesc.DepthFunc);
  io.samples(g.SmplDesc.Count);
}

void take(Description& d, const PipelineResourceLayoutDesc& layout, const SpecializationConstant* constants, uint32_t count) {
  for (uint32_t i = 0; i < layout.NumImmutableSamplers; ++i) {
    const ImmutableSamplerDesc& s = layout.ImmutableSamplers[i];
    if (s.SamplerOrTextureName) d.samplers.push_back({uint32_t(s.ShaderStages), s.SamplerOrTextureName, s.Desc});
  }
  for (uint32_t i = 0; i < count; ++i)
    if (constants[i].Name) d.constants.emplace_back(constants[i].Name, constants[i].Value);
}

std::string text_of(const Description& d) {
  Writer out;
  walk(out, d);
  return out.text;
}

std::string recipe_of(const GraphicsPipelineStateCreateInfo& info) {
  Description d;
  d.programs[0] = info.pVS->GetDesc().Name, d.programs[1] = info.pPS->GetDesc().Name;
  take(d, info.PSODesc.ResourceLayout, info.pSpecializationConstants, info.NumSpecializationConstants);
  d.graphics = info.GraphicsPipeline;
  return text_of(d);
}
std::string recipe_of(const ComputePipelineStateCreateInfo& info) {
  Description d;
  d.compute = true;
  d.programs[0] = info.pCS->GetDesc().Name;
  d.from_any_group = info.FromAnyGroup;
  take(d, info.PSODesc.ResourceLayout, info.pSpecializationConstants, info.NumSpecializationConstants);
  return text_of(d);
}

}  // namespace

std::string IRenderDevice::recipe(const GraphicsPipelineStateCreateInfo& info) { return recipe_of(info); }

void IRenderDevice::note_asked(std::string recipe) {
  std::lock_guard lock(asked_lock_);
  if (asked_.insert(recipe).second) asked_in_order_.push_back(std::move(recipe));
}
std::vector<std::string> IRenderDevice::asked() const {
  std::lock_guard lock(asked_lock_);
  return asked_in_order_;
}

void IRenderDevice::CreateGraphicsPipelineState(const GraphicsPipelineStateCreateInfo& info, IPipelineState** out) {
  if (!out) return;
  *out = nullptr;
  if (!info.pVS || !info.pPS) return;
  note_asked(recipe_of(info));
  make(info, out);
}
void IRenderDevice::CreateComputePipelineState(const ComputePipelineStateCreateInfo& info, IPipelineState** out) {
  if (!out) return;
  *out = nullptr;
  if (!info.pCS) return;
  note_asked(recipe_of(info));
  make(info, out);
}

void IRenderDevice::CreatePipelineState(const std::string& recipe, const ProgramByName& program, IPipelineState** out) {
  *out = nullptr;
  Description d;
  Reader in(recipe);
  walk(in, d);
  if (!in.good()) return backend::log(2, "weather: not a pipeline's recipe: %s", recipe.c_str());
  std::vector<ImmutableSamplerDesc> samplers;
  for (const auto& s : d.samplers) {
    ImmutableSamplerDesc one;
    one.ShaderStages = SHADER_TYPE(s.stages), one.SamplerOrTextureName = s.name.c_str(), one.Desc = s.desc;
    samplers.push_back(one);
  }
  std::vector<SpecializationConstant> constants;
  for (const auto& [name, value] : d.constants) {
    SpecializationConstant one;
    one.Name = name.c_str(), one.Value = value;
    constants.push_back(one);
  }
  const auto make_it = [&](auto& info) {
    info.PSODesc.Name = d.programs[d.compute ? 0 : 1].c_str();
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers.data();
    info.PSODesc.ResourceLayout.NumImmutableSamplers = uint32_t(samplers.size());
    info.pSpecializationConstants = constants.data();
    info.NumSpecializationConstants = uint32_t(constants.size());
    make(info, out);
  };
  const RefCntAutoPtr<IShader> first = program(d.programs[0].c_str());
  if (!first) return;
  if (d.compute) {
    ComputePipelineStateCreateInfo info;
    info.pCS = first;
    info.FromAnyGroup = d.from_any_group;
    return make_it(info);
  }
  const RefCntAutoPtr<IShader> second = program(d.programs[1].c_str());
  if (!second) return;
  GraphicsPipelineStateCreateInfo info;
  info.GraphicsPipeline = d.graphics;
  info.pVS = first, info.pPS = second;
  make_it(info);
}

IRenderDevice::Rehearsal IRenderDevice::rehearse(std::vector<std::string> recipes, const ProgramByName& program,
                                                 backend::Pool::Turn turn) {
  return device_->pool->rehearse("weather", [this, program, recipes = std::move(recipes)] {
    for (const std::string& recipe : recipes) {
      RefCntAutoPtr<IPipelineState> trial;
      CreatePipelineState(recipe, program, &trial);
    }
  }, turn);
}

void IRenderDevice::make_ahead(const std::vector<std::string>& recipes, size_t first, const ProgramByName& program,
                               backend::Pool::Turn turn) {
  if (!device_ || !device_->pool) return;
  const auto split = recipes.begin() + std::ptrdiff_t(std::min(first, recipes.size()));
  stop_ahead();
  ahead_[0] = rehearse({recipes.begin(), split}, program, turn);
  ahead_[1] = rehearse({split, recipes.end()}, program, backend::Pool::Turn::kBehind);
}

bool IRenderDevice::ahead_there(bool first_only) const {
  return (!ahead_[0] || ahead_[0]->ready()) && (first_only || !ahead_[1] || ahead_[1]->ready());
}

void IRenderDevice::make_more_ahead(std::vector<std::string> recipes, const ProgramByName& program, backend::Pool::Turn turn) {
  if (device_ && device_->pool) more_.push_back(rehearse(std::move(recipes), program, turn));
}

bool IRenderDevice::more_there() const {
  return std::all_of(more_.begin(), more_.end(), [](const Rehearsal& one) { return one->ready(); });
}

void IRenderDevice::stop_ahead() {
  more_.insert(more_.end(), std::begin(ahead_), std::end(ahead_));
  for (const Rehearsal& one : more_)
    if (one) device_->pool->end(*one);
  more_.clear();
  for (Rehearsal& one : ahead_) one.reset();
}

}  // namespace bf::render::gfx
