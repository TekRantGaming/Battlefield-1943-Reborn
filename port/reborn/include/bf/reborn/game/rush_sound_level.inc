// The sounds of Rush's stations (bf/reborn/rush_sound.h) on their way into a level's package. A part of rush_level.inc. Who starts
// them in the round is game/rush_sound.inc.
//
// A sound of the game is three files: the wave, a small one beside it, and a template that says how it is played. Ours are copies
// of the wrench's, which every map has, with our wave. An object of the level names each template, so the game has them all in
// memory when the round begins; the object itself never makes a sound.
namespace rush_sounds {
namespace sound = bf::reborn::rush::sound;
using bf::reborn::large::Copy;
using bf::reborn::large::need;
constexpr const char* kPattern = "sound/beach_sfx/weapons/gen wrench/bsfx_we_wrench_repair";
constexpr const char* kPatternId = "a5c244c0-f4c1-405c-92e7-cade14998fd1";  // of the template in it

// What the level names a template of ours by: a copy's ids come from its name.
std::string Named(const std::string& name) { return Lower(name) + "/" + Guid(Lower(name), kPatternId); }

// The level's part: one object for each template, after one that the island has already.
bool Name(Partition& level, const std::string& space) {
  const std::vector<Node*> sounds = level.OfType("GameSoundEntityData");
  if (sounds.empty()) {
    REXLOG_ERROR("BF rush levels: the island has no object that makes a sound");
    return false;
  }
  Node silent = *sounds[0];
  for (int i = 0; i < sound::kSounds; ++i)
    for (int station = 0; station < sound::stations(sound::Id(i)); ++station) {
      const std::string name = sound::template_name(sound::Id(i), station);
      SetAttr(silent, "guid", Upper(Guid(space, name)));
      SetText(silent, "Name", name), SetRef(silent, "Sound", Named(name)), SetByte(silent, "PlayFromClient", false);
      level.Add(silent);
    }
  return true;
}

OutEntry Template(const Archive& common, sound::Id id, int station, const std::string& wave) {
  const sound::Kind& kind = sound::kKinds[id];
  Copy c(common.Bytes(std::string(kPattern) + ".dbx"));
  Node& all = c.of("SoundTemplate");
  SetFloat(all, "Loudness", kind.loudness), SetFloat(all, "ObstructionRadius", kind.wide), SetFloat(all, "ReverbLoudness", kind.echo);
  SetInt(all, "MaxInstanceCount", 8);
  SetFloat(c.of("SoundSourceConeEmitter"), "MinDistance", kind.near_by), SetFloat(c.of("SoundSourceConeEmitter"), "DistanceSlope", kind.slope);
  SetRef(c.of("SamplerWaveMapEntry"), "Wave", wave), SetText(c.of("SamplerWaveMapEntry"), "Loop", kind.loop ? "LtForward" : "LtNone");
  const Node& sampler = c.of("SamplerGroup");
  for (const auto& [port, value] : {std::pair{"Delay", 0.0f}, {"Amplitude", 1.0f}, {"Pitch", 1.0f}})
    c.number(RefOf(sampler, port).c_str(), "UnconnectedValue", value);
  OutEntry out;
  const std::string name = sound::template_name(id, station);
  need(c.finish(name, out, "SoundTemplate", true) == Named(name), "the wrench's sound is not as known");
  return out;
}

// Our files for the package. `common`: the game's package that every level has.
bool Files(std::vector<OutEntry>& entries, const Archive& common) try {
  for (int i = 0; i < sound::kSounds; ++i) {
    const auto id = sound::Id(i);
    for (int station = 0; station < sound::stations(id); ++station) {
      const std::string name = sound::wave_name(id, station);
      Copy beside(common.Bytes(std::string(kPattern) + "_01_wave.dbx"));
      Node& asset = beside.of("WaveAsset");
      SetText(asset, "SourceFile", name + ".wav"), SetFloat(asset, "LengthInSeconds", float(sound::seconds_of(id)));
      OutEntry file;
      const std::string wave = beside.finish(name, file, "WaveAsset", true);
      entries.push_back(std::move(file));
      entries.push_back({name + ".res", "Wave", sound::wave_file(sound::make(id, station))});
      entries.push_back(Template(common, id, station, wave));
    }
  }
  return true;
} catch (const std::exception& e) {
  REXLOG_ERROR("BF rush levels: the stations' sounds could not be made: {}", e.what());
  return false;
}
}  // namespace rush_sounds
