  // The Christmas event in a match of this PC (christmas_host.h). Taken in by gm_host.cpp inside its class Host, after
  // the world and the chat: what gmhost.py does for the event on the official server.
  struct ChristmasWorld {
    bool admin = false;  // an admin set the world: the event's storm is over for this match (D609)
    bool calm = false;   // a Capture the Flag round's quiet day
    double without = 0;  // seconds since a mode with its own sky was last heard
    ::weathersphere::StormWander wander;
  } christmas;
  bf::reborn::christmas_host::Music christmas_music;
  Clock::time_point christmas_events_at{}, christmas_states_at{};

  // The weather of a round (gmhost.py christmas_storm): a snow storm that wanders between light and medium. None in a
  // round of the boss or of the presents, which have their own sun, nor in one at dawn. A calm day for the flags.
  void ChristmasWeather(double dt) {
    namespace ws = ::weathersphere;
    namespace event = bf::reborn::christmas_host;
    if (!event::on()) return;
    auto& w = christmas.wander;
    const bool own_sky = event::phase(event::kBoss) != 0 || event::phase(event::kPresents) != 0;
    if (world.event != 0 || christmas.admin || own_sky) {
      christmas.without = 0;
      if (!w.started()) return;
      w = {}, christmas.calm = false;
      if (own_sky && world.event == 0 && !christmas.admin) {
        PlainWorld();
        world.wind = world.base_wind;
        world.climate.line = ws::kLineCustom, world.climate.level = ws::kLevelCustom, world.climate.dust = 0;
      }
      Note(fmt::format("world: the Christmas storm stops: {}", christmas.admin ? "an admin set the world"
                                                               : own_sky       ? "this round has its own sky"
                                                                               : "the round has its own weather"));
      return;
    }
    // (A round's first moments: its mode has not said yet that it plays.)
    christmas.without += dt;
    if (!w.started()) {
      if (christmas.without < 3.0) return;
      ws::WanderConfig config;
      config.weights[ws::kLevelFair] = config.weights[ws::kLevelHeavy] = config.weights[ws::kLevelFull] = 0;
      config.weights[ws::kLevelLight] = 0.75f, config.weights[ws::kLevelMedium] = 0.25f;
      const uint64_t seed = uint64_t(Clock::now().time_since_epoch().count());
      const int first = seed / 997 % 4 == 0 ? ws::kLevelMedium : ws::kLevelLight;
      w.Start(ws::kLineBlizzard, first, ws::Values(ws::kLineBlizzard, first), seed, config);
      Note(fmt::format("world: the Christmas storm starts as {}: the next change in {:.0f} s",
                       ws::PresetId(ws::kLineBlizzard, first), w.Interval()));
    }
    if (w.Step(dt))
      Note(fmt::format("world: the Christmas storm turns from {} to {} over {:.0f} s", ws::LevelName(w.From()),
                       ws::LevelName(w.To()), w.Duration()));
    const bool calm = !bf1943::ctf::HostBody(nullptr).empty();
    if (calm != christmas.calm) {
      christmas.calm = calm;
      Note(calm ? "world: a round of Capture the Flag: a calm day with snow" : "world: the Christmas storm again");
    }
    static constexpr ws::PresetValues kCalmDay = {0.600f, 0.350f, 0.089f, 0.120f, -1.1f, 0.0f};
    const ws::PresetValues& v = calm ? kCalmDay : w.Now();
    world.cover = v.cloud_cover, world.weather = v.weather, world.wind = v.wind, world.fog = v.fog;
    world.climate.line = ws::kLineBlizzard, world.climate.level = calm ? ws::kLevelFair : w.Level();
    world.climate.temperature = v.temperature, world.climate.dust = v.dust;
    world.storm_type = 0;
  }

  // The event itself every two seconds, and the states of its modes as fresh as they are.
  void ChristmasTick(Clock::time_point now) {
    namespace event = bf::reborn::christmas_host;
    if (!event::on() || comms.empty()) return;
    if (now - christmas_events_at >= std::chrono::seconds(2)) {
      christmas_events_at = now;
      const Bytes body = {char(1), char(1)};
      for (const CommsClient& c : comms) CommsSend(event::kEvents, body, c.addr);
    }
    for (const int kind : {event::kBoss, event::kCoral, event::kPresents})
      if (const std::string body = event::fresh(kind); !body.empty())
        for (const CommsClient& c : comms) CommsSend(kind, body, c.addr);
  }
  // In every turn of the loop: a frame of the music is 24 ms long.
  void ChristmasMusic() {
    namespace event = bf::reborn::christmas_host;
    if (!event::on()) return;
    std::filesystem::path folder = bf1943::ExecutableDir() / "data" / "christmas" / "event";
#if defined(BF_DEV_TOOLS)
    if (const char* v = std::getenv("BF_DEV_CHRISTMAS_MUSIC"); v && *v) folder = v;
#endif
    christmas_music.step(
        std::chrono::duration<double>(Clock::now().time_since_epoch()).count(), folder, event::fresh(event::kBoss),
        [this](const std::string& body) {
          for (const CommsClient& c : comms) CommsSend(bf::reborn::christmas_host::kMusic, body, c.addr);
        },
        [this](const std::string& text) { Note(text); });
  }
