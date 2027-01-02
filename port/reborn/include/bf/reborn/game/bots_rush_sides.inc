// Rush: the players have changed sides and the bots have not, so one side has too many (docs/r2d/rush.md, "The sides"). Half of the
// difference leaves before the new level begins, all at once, and as many new ones come on the other side. A part of
// BotsLevelChange (bots.cpp), inside the function: nobody sees one go, no bot has lived on the new level yet.
{
  int side[3] = {};
  std::vector<Bot*> stay[3];
  bool noted = false;
  if ((Load32(base, 0x82AF574C) & 1) != 0)
    if (const uint32_t manager = Load32(base, 0x82AF56F0 + 40); Readable(manager, 128)) {
      const uint32_t begin = Load32(base, manager + 84), end = Load32(base, manager + 88);
      if (begin < end && end - begin <= 4 * 128 && Readable(begin, end - begin))
        for (uint32_t at = begin; at < end; at += 4) {
          const uint32_t p = Load32(base, at);
          if (!Readable(p, 0x140) || IsBotPlayer(p)) continue;
          const int next = bf::reborn::rush::next_side(base, p), team = next ? next : int(Load32(base, p + 48));
          noted = noted || next != 0;
          if (team == 1 || team == 2) ++side[team];
        }
    }
  if (noted) {
    for (Bot& b : g.bots)
      if (const int team = int(Load32(base, b.player + 48)); !b.leaving && (team == 1 || team == 2)) ++side[team], stay[team].push_back(&b);
    const int more = side[1] > side[2] ? 1 : 2, go = std::min(int(stay[more].size()), std::abs(side[1] - side[2]) / 2);
    for (int k = 0; k < go; ++k) stay[more][size_t(k)]->leaving = stay[more][size_t(k)]->evening = true;
    REXLOG_INFO("BF rush: the next round starts with {} for the US and {} for Japan: {} bots leave and come back on the other side", side[1], side[2], go);
  }
}
