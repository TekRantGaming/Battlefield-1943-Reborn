# D265 (0.4.8.10): the build stops when the translator's shader variant layout (SpirvShaderTranslator::Modification)
# changes and nobody decided what that means for stored records. 0.4.8.6 added Modification::vertex::nan_clip without
# raising the storage version or working the bit out at load, and every stored pipeline (the shipped list's 3,371)
# stopped matching a draw: everything a level needed was made in play, its draws skipped meanwhile.
#
# What is hashed: every bit field and constant declaration of the union (comments and blank lines left out).
# When this stops the build, for each new or changed field decide one of:
#  - the draws set it from this device or a setting: work it out at load (draw.cpp StoredVertexModification, D265;
#    D164 for the pixel position), so old records keep matching; or
#  - stored records cannot be converted: raise kVersion in src/storage.cpp (every player's records start again, and
#    the shipped list bf/data/shaders/*.nxr must be rebuilt in the same change);
# then put the new hash below.
# D802 (16 Dec 2026): pixel.param_gen_reduced, appended after the last pixel field in bits every stored record has 0, so
# old records keep their meaning (no load rule, no version raise). Set only by a draw into a temporal upscaler's reduced
# view: a record stored with it is that view's own pipeline, valid as stored.
set(NATIVE_X_RENDERER_MODIFICATION_LAYOUT "fb251db17f97afa5" CACHE INTERNAL "")

function(native_x_renderer_check_modification_layout header)
  file(READ "${header}" _text)
  string(FIND "${_text}" "union Modification {" _begin)
  string(FIND "${_text}" "GetVertexClipDistanceCount" _end)
  if(_begin LESS 0 OR _end LESS _begin)
    message(FATAL_ERROR "NativeXRenderer: SpirvShaderTranslator::Modification not found in ${header} (D265)")
  endif()
  math(EXPR _length "${_end} - ${_begin}")
  string(SUBSTRING "${_text}" ${_begin} ${_length} _union)
  string(REGEX MATCHALL "[^\n]*(:[ ]*[A-Za-z0-9_:]+;|kVersion[^\n]*;)" _fields "${_union}")
  set(_layout "")
  foreach(_field IN LISTS _fields)
    string(STRIP "${_field}" _field)
    if(_field AND NOT _field MATCHES "^(//|/[*]|[*])")
      string(REGEX REPLACE "[ \t]+" " " _field "${_field}")
      string(APPEND _layout "${_field}\n")
    endif()
  endforeach()
  string(SHA256 _hash "${_layout}")
  string(SUBSTRING "${_hash}" 0 16 _hash)
  if(NOT _hash STREQUAL NATIVE_X_RENDERER_MODIFICATION_LAYOUT)
    message(FATAL_ERROR "NativeXRenderer: the shader variant layout changed (SpirvShaderTranslator::Modification, "
                        "hash ${_hash}, recorded ${NATIVE_X_RENDERER_MODIFICATION_LAYOUT}). Stored pipelines carry "
                        "these bits: decide for each change whether it is worked out at load or the storage version "
                        "is raised (cmake/modification_layout.cmake says how, D265), then record the new hash there.\n"
                        "The fields hashed:\n${_layout}")
  endif()
endfunction()
