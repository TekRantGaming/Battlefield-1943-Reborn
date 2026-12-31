#pragma once
#include <cstdio>

namespace bf::render::features {
struct FeatureHost;
}

void bf_features_event_attach(const bf::render::features::FeatureHost& host);
void bf_features_event_report(FILE* out);
