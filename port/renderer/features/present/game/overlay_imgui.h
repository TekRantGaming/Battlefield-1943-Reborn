// Dear ImGui's draw data on our Overlay (task T-0210, D75): NativeXRenderer 0.4.8.7's Overlay::RenderOverlays,
// UpdateTextures and ReleaseTextures (overlay.cpp; MIT, Copyright (c) 2026 Gustavo Garcia), the parts that read and
// write Dear ImGui's types. The GPU work is ../src/overlay.cpp. Header only: the game glue (an rex::IOverlayRenderer
// that the UI system's DrawOverlays calls) and the test (test/test_present.cpp) both include it after <imgui.h>.
#pragma once
#include <cstdint>
#include <vector>

#include "../src/overlay.h"

namespace bf::render::present {

static_assert(sizeof(ImDrawVert) == sizeof(OverlayVertex), "ImDrawVert is position, texture coordinates, colour");
static_assert(sizeof(ImDrawIdx) == 2, "our overlay draws 16 bit indices, as the SDK's Dear ImGui has them");

// One overlay frame of the UI system over `target`, recorded into `cmd`. The caller does what NativeXRenderer's
// Overlay::Present does around it: nothing at all for a target with no width or height.
inline void render_imgui(Overlay& overlay, VkCommandBuffer cmd, const PassTarget& target, ImDrawData& draw_data) {
  // UpdateTextures: the requests, answered on Dear ImGui's textures.
  std::vector<OverlayTextureRequest> requests;
  std::vector<ImTextureData*> asked;
  if (draw_data.Textures) {
    for (ImTextureData* texture : *draw_data.Textures) {
      OverlayTextureRequest request;
      request.key = texture;
      switch (texture->Status) {
        case ImTextureStatus_WantCreate:
          request.want = OverlayWant::kCreate;
          break;
        case ImTextureStatus_WantUpdates:
          request.want = OverlayWant::kUpdate;
          break;
        case ImTextureStatus_WantDestroy:
          request.want = OverlayWant::kDestroy;
          break;
        default:
          continue;
      }
      request.width = texture->Width;
      request.height = texture->Height;
      request.alpha8 = texture->Format == ImTextureFormat_Alpha8;
      request.pixels = texture->Pixels;
      requests.push_back(request);
      asked.push_back(texture);
    }
  }
  overlay.update_textures(cmd, requests);
  for (size_t i = 0; i < requests.size(); ++i) {
    if (requests[i].made) {
      asked[i]->SetTexID(static_cast<ImTextureID>(requests[i].id));
      asked[i]->SetStatus(ImTextureStatus_OK);
    } else if (requests[i].destroyed) {
      asked[i]->SetTexID(ImTextureID_Invalid);
      asked[i]->SetStatus(ImTextureStatus_Destroyed);
    }
  }
  // The frame, its texture ids read after the updates.
  OverlayFrame frame;
  frame.display_x = draw_data.DisplayPos.x;
  frame.display_y = draw_data.DisplayPos.y;
  frame.display_w = draw_data.DisplaySize.x;
  frame.display_h = draw_data.DisplaySize.y;
  frame.list_count = draw_data.CmdListsCount;
  frame.total_vertices = draw_data.TotalVtxCount;
  frame.total_indices = draw_data.TotalIdxCount;
  for (const ImDrawList* list : draw_data.CmdLists) {
    OverlayList out;
    out.vertices = reinterpret_cast<const OverlayVertex*>(list->VtxBuffer.Data);
    out.vertex_count = list->VtxBuffer.Size;
    out.indices = list->IdxBuffer.Data;
    out.index_count = list->IdxBuffer.Size;
    for (const ImDrawCmd& cmd_in : list->CmdBuffer) {
      OverlayCommand command;
      command.clip[0] = cmd_in.ClipRect.x;
      command.clip[1] = cmd_in.ClipRect.y;
      command.clip[2] = cmd_in.ClipRect.z;
      command.clip[3] = cmd_in.ClipRect.w;
      command.callback = cmd_in.UserCallback != nullptr;
      command.element_count = cmd_in.ElemCount;
      if (!command.callback && command.element_count) command.texture = uint64_t(cmd_in.GetTexID());
      command.vertex_offset = cmd_in.VtxOffset;
      command.index_offset = cmd_in.IdxOffset;
      out.commands.push_back(command);
    }
    frame.lists.push_back(out);
  }
  overlay.draw(cmd, target, frame);
}

// ReleaseTextures: before another renderer takes the window, on the UI thread between frames.
inline void release_imgui_textures(Overlay& overlay) {
  for (const void* key : overlay.release_textures()) {
    auto* texture = const_cast<ImTextureData*>(static_cast<const ImTextureData*>(key));
    texture->SetTexID(ImTextureID_Invalid);
    texture->SetStatus(ImTextureStatus_WantCreate);
  }
}

}  // namespace bf::render::present
