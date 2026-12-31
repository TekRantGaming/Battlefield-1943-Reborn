// Written by recipes.py from the reports of game tests. Not to be edited.
"0 sky_vs sky_clouds_ps 11 2 shapeTex 146 2 detailTex 146 2 weatherTex 146 2 cloudDepthTex 74825 2 stormCloudTex "
"74898 2 stormConvTex 74898 2 cloudMassTex 74898 2 cloudShadowTex 74898 2 cloudLightTex 65682 2 cloudLightFarTex "
"65682 2 cloudReachTex 74825 0 2 97 0 15 97 0 15 0 0 1 0 1 0 1 1",
"0 sky_vs sky_clouds_resolve_ps 7 2 weatherTex 146 2 cloudTex 74898 2 historyTex 74898 2 whereTex 74898 2 "
"whereHistoryTex 74898 2 cloudPrevTex 74898 2 wherePrevTex 74898 0 2 97 0 15 97 0 15 0 0 1 0 1 0 1 1",
"0 sky_vs sky_ps 9 2 weatherTex 146 2 depthTex 74825 2 cloudTex 74898 2 shapeDebugTex 146 2 detailDebugTex 146 2 "
"skyTableTex 74898 2 airThroughTex 74898 2 airManyTex 74898 2 layerHashTex 73 0 1 97 0 15 "
"0 0 1 0 1 0 1 1",
"1 sky_cloud_light_cs 7 4 weatherTex 146 4 shapeTex 146 4 detailTex 146 4 stormCloudTex 74898 4 stormConvTex "
"74898 4 cloudMassTex 74898 4 cloudReachTex 74825 0",
"1 cloud_reach_cs 0 0",
"1 cloud_reach_wide_cs 0 0",
"1 cloud_tiles_cs 0 0",
"0 sky_vs sky_shadow_blur_ps 2 2 shadowInTex 74825 2 weatherTex 146 0 1 97 0 15 0 0 1 0 1 0 1 1",
"0 sky_vs sky_clouds_over_ps 4 2 weatherTex 74898 2 depthTex 74825 2 cloudTex 74898 2 whereTex 74898 0 1 97 1 15 "
"1 4 0 0 1 0 0 0 1 0 1 0 1 1",
"0 sky_vs sky_sea_ps 16 2 weatherTex 146 2 depthTex 74825 2 coverTex 74825 2 sceneTex 74898 2 seaMaskTex 74825 2 "
"seaAfterTex 74825 2 seaFloorTex 74825 2 shapeTex 146 2 detailTex 146 2 overCloudTex 74898 2 overWhereTex 74898 2 "
"stormCloudTex 74898 2 stormConvTex 74898 2 groundTex 74898 2 worldDepthTex 74825 2 heightTex 74825 0 1 100 0 15 "
"0 0 1 0 1 0 1 1",
"1 sky_rain_map_cs 7 4 weatherTex 146 4 shapeTex 146 4 detailTex 146 4 stormCloudTex 74898 4 stormConvTex 74898 4 "
"cloudMassTex 74898 4 rainLastTex 74825 0",
"1 sky_wind_map_cs 2 4 weatherTex 146 4 heightTex 74825 0",
"1 sky_froxel_lean_cs 6 4 cloudShadowTex 74898 4 froxelLastTex 74898 4 weatherTex 146 4 skyTableTex 74898 4 "
"airThroughTex 74898 4 airManyTex 74898 0",
"0 sun_rays_vs sun_rays_mask_ps 3 2 colorTex 74898 2 depthTex 74825 2 worldTex 74825 0 1 97 0 15 0 0 1 0 1 0 1 1",
"0 sun_rays_vs sun_rays_smear_ps 1 2 raysTex 74898 0 1 97 0 15 0 0 1 0 1 0 1 1",
"0 sky_vs sky_glow_ps 3 2 glowSrcTex 74898 2 glowLowerTex 74898 2 weatherTex 146 0 1 97 0 15 0 0 1 0 1 0 1 1",
"0 sun_rays_vs sun_rays_composite_ps 3 2 raysTex 74898 2 depthTex 74825 2 worldTex 74825 0 1 97 1 7 1 1 0 0 1 0 0 "
"0 1 0 1 0 1 1",
"0 night_vs night_ps 8 2 colorTex 74825 2 depthTex 74825 2 worldDepthTex 74825 2 glowTex 74898 2 effectLightsTex "
"74825 2 spriteSeenTex 74825 2 layerTex 74825 2 beforeTex 74825 0 1 37 0 15 0 0 1 0 1 0 1 1",
"1 night_lights_cs 8 4 colorTex 74825 4 depthTex 74825 4 worldDepthTex 74825 4 glowTex 74898 4 effectLightsTex "
"74825 4 spriteSeenTex 74825 4 layerTex 74825 4 beforeTex 74825 0",
"0 night_vs night_seen_ps 8 2 colorTex 74825 2 depthTex 74825 2 worldDepthTex 74825 2 glowTex 74898 2 "
"effectLightsTex 74825 2 spriteSeenTex 74825 2 layerTex 74825 2 beforeTex 74825 0 1 109 0 15 0 0 1 0 1 0 1 1",
"1 ground_fog_predict_cs 4 4 g_vel 74898 4 g_fog 74898 4 g_amount 74898 4 g_solid 74898 0",
"1 ground_fog_correct_cs 9 4 g_vel 74898 4 g_fog 74898 4 g_amount 74898 4 g_guess_motion 74898 4 g_guess_fog "
"74898 4 g_guess_amount 74898 4 g_aux 74898 4 g_solid 74825 4 g_height 74825 0",
"1 ground_fog_divergence_cs 3 4 g_motion 74825 4 g_solid 74825 4 g_pressure_last 74898 0",
"1 ground_fog_jacobi_cs 3 4 g_p 74825 4 g_aux 74825 4 g_solid 74825 0",
"1 ground_fog_project_cs 2 4 g_p 74825 4 g_solid 74825 0",
"1 ground_fog_carry_cs 1 4 g_solid_in 74898 0",
"1 ground_fog_mark_cs 2 4 g_depth 74825 4 g_height 74825 0",
"1 fluid_lean_scan_cs 0 0",
"1 fluid_lean_near_cs 0 0",
"1 fluid_lean_predict_cs 0 0",
"1 fluid_lean_sort_cs 0 0",
"1 fluid_lean_pressure_cs 0 0",
"1 fluid_lean_push_cs 0 0",
"1 fluid_lean_curl_cs 0 0",
"1 fluid_lean_turn_cs 0 0",
"1 fluid_lean_grid_splat_cs 0 0",
"1 fluid_lean_arrive_cs 0 0",
"1 fluid_grid_resolve_cs 0 0",
"1 fluid_clouds_cs 5 4 g_pattern 74898 4 g_cloud_in 74898 4 g_conv_in 74898 4 g_weather 146 4 g_shape 146 0",
"1 particles_sim_cs 6 4 g_height 74825 4 g_block 74825 4 g_puddle_noise 146 4 g_sim_depth 74825 4 g_sim_surface "
"74825 4 g_sim_world_depth 74825 0 1",
"0 particles_draw_vs particles_draw_ps 4 2 g_sprites 74898 2 g_depth 74825 2 g_scene 74898 2 g_world_depth 74825 "
"0 1 97 1 15 1 5 0 0 1 0 0 0 1 0 1 0 1 1",
"0 sky_vs sky_lens_ps 5 2 sceneTex 74825 2 glassTex 74825 2 worldDepthTex 74825 2 viewDepthTex 74825 2 reflectTex "
"74898 0 1 97 0 15 0 0 1 0 1 0 1 1",
"1 sky_snow_shelter_cs 3 4 heightTex 74825 4 blockTex 74825 4 shelterLastTex 74825 0",
"0 sky_vs sky_fog_ps 16 2 weatherTex 146 2 depthTex 74825 2 coverTex 74825 2 sceneTex 74898 2 seaMaskTex 74825 2 "
"seaAfterTex 74825 2 seaFloorTex 74825 2 shapeTex 146 2 detailTex 146 2 overCloudTex 74898 2 overWhereTex 74898 2 "
"stormCloudTex 74898 2 stormConvTex 74898 2 groundTex 74898 2 worldDepthTex 74825 2 heightTex 74825 0 1 97 1 15 1 "
"4 0 0 1 0 0 0 1 0 1 0 1 1",
"1 cloud_mass_clear_cs 0 0",
"1 cloud_mass_move_cs 1 4 g_weather 146 0",
"1 cloud_mass_resolve_cs 1 4 g_prev 74898 0",
"0 depth_copy_vs snow_grass_ps 1 2 srcTex 146 0 1 37 0 15 0 0 1 0 1 0 1 1",
"0 depth_copy_vs snow_grass_ps 1 2 srcTex 146 0 1 43 0 15 0 0 1 0 1 0 1 1",
"0 sky_vs sky_blockers_kept_ps 1 2 lastTex 74825 0 0 126 0 1 0 1 1 1 4",
"0 sky_vs sky_wet_columns_ps 2 2 meshA 74825 2 columnsTex 74825 0 1 109 0 15 0 0 1 0 1 0 1 1",
"0 sky_wet_squares_vs sky_wet_ps 7 2 srcTex 74898 2 meshA 74825 2 meshB 74825 2 beadTex 146 2 dripTex 146 2 "
"columnsTex 74825 1 squaresTex 74825 0 1 37 0 15 0 1 1 0 1 0 1 1",
"0 sky_wet_levels_vs sky_wet_levels_ps 2 2 aboveTex 74834 1 squaresTex 74825 0 1 37 0 15 0 1 1 0 1 0 1 1",
"0 sky_vs sky_wet_squares_ps 2 2 meshA 74825 2 columnsTex 74825 0 1 9 0 15 0 0 1 0 1 0 1 1",
"0 sky_vs sky_wet_ps 6 2 srcTex 74898 2 meshA 74825 2 meshB 74825 2 beadTex 146 2 dripTex 146 2 columnsTex 74825 "
"0 1 37 0 15 0 0 1 0 1 0 1 1",
"0 sky_vs sky_wet_ps 6 2 srcTex 74898 2 meshA 74825 2 meshB 74825 2 beadTex 146 2 dripTex 146 2 columnsTex 74825 "
"0 1 97 0 15 0 0 1 0 1 0 1 1",
"0 depth_copy_vs depth_copy_ps 1 2 depthTex 74825 0 1 100 0 15 0 0 1 0 1 0 1 1",
"1 terrain_probe_cs 1 4 g_height 74825 0",
"0 night_vs night_layer_ps 8 2 colorTex 74825 2 depthTex 74825 2 worldDepthTex 74825 2 glowTex 74898 2 "
"effectLightsTex 74825 2 spriteSeenTex 74825 2 layerTex 74825 2 beforeTex 74825 0 1 97 0 15 0 0 1 0 1 0 1 1",
"0 sky_vs sky_wet_relief_ps 1 2 srcTex 74898 0 1 109 0 15 0 0 1 0 1 0 1 1",
"1 terrain_plain_cs 1 4 g_height 74825 0",
"0 sky_vs sky_fog_lean_ps 16 2 weatherTex 146 2 depthTex 74825 2 coverTex 74825 2 sceneTex 74898 2 seaMaskTex "
"74825 2 seaAfterTex 74825 2 seaFloorTex 74825 2 shapeTex 146 2 detailTex 146 2 overCloudTex 74898 2 overWhereTex "
"74898 2 stormCloudTex 74898 2 stormConvTex 74898 2 groundTex 74898 2 worldDepthTex 74825 2 heightTex 74825 1 "
"SC_FV_SNOW_LYING 0 1 97 1 15 1 4 0 0 1 0 0 0 1 0 1 0 1 1",
"1 sky_cloud_light_cs 7 4 weatherTex 146 4 shapeTex 146 4 detailTex 146 4 stormCloudTex 74898 4 stormConvTex "
"74898 4 cloudMassTex 74898 4 cloudReachTex 74825 4 SC_CV_MASS 0 SC_CV_HURRICANE 0 SC_CV_RAIN_CELL 0 SC_CV_STORM "
"0",
"0 sky_vs sky_clouds_ps 11 2 shapeTex 146 2 detailTex 146 2 weatherTex 146 2 cloudDepthTex 74825 2 stormCloudTex "
"74898 2 stormConvTex 74898 2 cloudMassTex 74898 2 cloudShadowTex 74898 2 cloudLightTex 65682 2 cloudLightFarTex "
"65682 2 cloudReachTex 74825 7 SC_CV_MASS 0 SC_CV_HURRICANE 0 SC_CV_RAIN_CELL 0 SC_CV_WAKES 0 SC_CV_FLASH 0 "
"SC_CV_CUBE 0 SC_CV_STORM 0 2 97 0 15 97 0 15 0 0 1 0 1 0 1 1",
"0 sky_vs sky_clouds_ps 11 2 shapeTex 146 2 detailTex 146 2 weatherTex 146 2 cloudDepthTex 74825 2 stormCloudTex "
"74898 2 stormConvTex 74898 2 cloudMassTex 74898 2 cloudShadowTex 74898 2 cloudLightTex 65682 2 cloudLightFarTex "
"65682 2 cloudReachTex 74825 8 SC_CV_MASS 0 SC_CV_HURRICANE 0 SC_CV_RAIN_CELL 0 SC_CV_WAKES 0 SC_CV_FLASH 0 "
"SC_CV_MAPS 0 SC_CV_CUBE 0 SC_CV_STORM 0 2 97 0 15 97 0 15 0 0 1 0 1 0 1 1",
"0 sky_vs sky_clouds_ps 11 2 shapeTex 146 2 detailTex 146 2 weatherTex 146 2 cloudDepthTex 74825 2 stormCloudTex "
"74898 2 stormConvTex 74898 2 cloudMassTex 74898 2 cloudShadowTex 74898 2 cloudLightTex 65682 2 cloudLightFarTex "
"65682 2 cloudReachTex 74825 7 SC_CV_MASS 0 SC_CV_HURRICANE 0 SC_CV_RAIN_CELL 0 SC_CV_WAKES 0 SC_CV_FLASH 0 "
"SC_CV_MAPS 0 SC_CV_STORM 0 2 97 0 15 97 0 15 0 0 1 0 1 0 1 1",
"1 sky_cloud_light_cs 7 4 weatherTex 146 4 shapeTex 146 4 detailTex 146 4 stormCloudTex 74898 4 stormConvTex "
"74898 4 cloudMassTex 74898 4 cloudReachTex 74825 3 SC_CV_MASS 0 SC_CV_HURRICANE 0 SC_CV_RAIN_CELL 0",
"0 sky_vs sky_clouds_ps 11 2 shapeTex 146 2 detailTex 146 2 weatherTex 146 2 cloudDepthTex 74825 2 stormCloudTex "
"74898 2 stormConvTex 74898 2 cloudMassTex 74898 2 cloudShadowTex 74898 2 cloudLightTex 65682 2 cloudLightFarTex "
"65682 2 cloudReachTex 74825 6 SC_CV_MASS 0 SC_CV_HURRICANE 0 SC_CV_RAIN_CELL 0 SC_CV_WAKES 0 SC_CV_FLASH 0 "
"SC_CV_CUBE 0 2 97 0 15 97 0 15 0 0 1 0 1 0 1 1",
"0 sky_vs sky_clouds_ps 11 2 shapeTex 146 2 detailTex 146 2 weatherTex 146 2 cloudDepthTex 74825 2 stormCloudTex "
"74898 2 stormConvTex 74898 2 cloudMassTex 74898 2 cloudShadowTex 74898 2 cloudLightTex 65682 2 cloudLightFarTex "
"65682 2 cloudReachTex 74825 7 SC_CV_MASS 0 SC_CV_HURRICANE 0 SC_CV_RAIN_CELL 0 SC_CV_WAKES 0 SC_CV_FLASH 0 "
"SC_CV_MAPS 0 SC_CV_CUBE 0 2 97 0 15 97 0 15 0 0 1 0 1 0 1 1",
"0 sky_vs sky_clouds_ps 11 2 shapeTex 146 2 detailTex 146 2 weatherTex 146 2 cloudDepthTex 74825 2 stormCloudTex "
"74898 2 stormConvTex 74898 2 cloudMassTex 74898 2 cloudShadowTex 74898 2 cloudLightTex 65682 2 cloudLightFarTex "
"65682 2 cloudReachTex 74825 6 SC_CV_MASS 0 SC_CV_HURRICANE 0 SC_CV_RAIN_CELL 0 SC_CV_WAKES 0 SC_CV_FLASH 0 "
"SC_CV_MAPS 0 2 97 0 15 97 0 15 0 0 1 0 1 0 1 1",
"0 sky_vs sky_clouds_ps 11 2 shapeTex 146 2 detailTex 146 2 weatherTex 146 2 cloudDepthTex 74825 2 stormCloudTex "
"74898 2 stormConvTex 74898 2 cloudMassTex 74898 2 cloudShadowTex 74898 2 cloudLightTex 65682 2 cloudLightFarTex "
"65682 2 cloudReachTex 74825 6 SC_CV_MASS 0 SC_CV_HURRICANE 0 SC_CV_RAIN_CELL 0 SC_CV_WAKES 0 SC_CV_MAPS 0 "
"SC_CV_CUBE 0 2 97 0 15 97 0 15 0 0 1 0 1 0 1 1",
"0 sky_vs sky_clouds_ps 11 2 shapeTex 146 2 detailTex 146 2 weatherTex 146 2 cloudDepthTex 74825 2 stormCloudTex "
"74898 2 stormConvTex 74898 2 cloudMassTex 74898 2 cloudShadowTex 74898 2 cloudLightTex 65682 2 cloudLightFarTex "
"65682 2 cloudReachTex 74825 5 SC_CV_MASS 0 SC_CV_HURRICANE 0 SC_CV_RAIN_CELL 0 SC_CV_WAKES 0 SC_CV_MAPS 0 2 97 0 "
"15 97 0 15 0 0 1 0 1 0 1 1",
"0 sky_vs sky_clouds_ps 11 2 shapeTex 146 2 detailTex 146 2 weatherTex 146 2 cloudDepthTex 74825 2 stormCloudTex "
"74898 2 stormConvTex 74898 2 cloudMassTex 74898 2 cloudShadowTex 74898 2 cloudLightTex 65682 2 cloudLightFarTex "
"65682 2 cloudReachTex 74825 5 SC_CV_MASS 0 SC_CV_HURRICANE 0 SC_CV_RAIN_CELL 0 SC_CV_WAKES 0 SC_CV_CUBE 0 2 97 0 "
"15 97 0 15 0 0 1 0 1 0 1 1",
"0 sky_vs sky_fog_lean_ps 16 2 weatherTex 146 2 depthTex 74825 2 coverTex 74825 2 sceneTex 74898 2 seaMaskTex "
"74825 2 seaAfterTex 74825 2 seaFloorTex 74825 2 shapeTex 146 2 detailTex 146 2 overCloudTex 74898 2 overWhereTex "
"74898 2 stormCloudTex 74898 2 stormConvTex 74898 2 groundTex 74898 2 worldDepthTex 74825 2 heightTex 74825 18 "
"SC_FV_SURF 0 SC_FV_SHAFTS 0 SC_FV_RAIN 0 SC_FV_FLAKES 0 SC_FV_SNOW_LYING 0 SC_FV_WET 0 SC_FV_BOLT 0 "
"SC_FV_WIND_FOG 0 SC_FV_DEBUG 0 SC_FV_LAYER 0 SC_FV_SNOW_AIR 0 SC_FV_ROOMS 0 SC_FV_GLOW 0 SC_FV_STORM 0 "
"SC_FV_RAIN_CELLS 0 SC_FV_SHOW 0 SC_FV_RARE 0 SC_FOG_FLAGS 1016832 1 97 1 15 1 4 0 0 1 0 0 0 1 0 1 0 1 1",
"0 sky_vs sky_fog_lean_ps 16 2 weatherTex 146 2 depthTex 74825 2 coverTex 74825 2 sceneTex 74898 2 seaMaskTex "
"74825 2 seaAfterTex 74825 2 seaFloorTex 74825 2 shapeTex 146 2 detailTex 146 2 overCloudTex 74898 2 overWhereTex "
"74898 2 stormCloudTex 74898 2 stormConvTex 74898 2 groundTex 74898 2 worldDepthTex 74825 2 heightTex 74825 17 "
"SC_FV_SURF 0 SC_FV_SHAFTS 0 SC_FV_RAIN 0 SC_FV_FLAKES 0 SC_FV_SNOW_LYING 0 SC_FV_WET 0 SC_FV_BOLT 0 "
"SC_FV_WIND_FOG 0 SC_FV_DEBUG 0 SC_FV_LAYER 0 SC_FV_SNOW_AIR 0 SC_FV_ROOMS 0 SC_FV_STORM 0 SC_FV_RAIN_CELLS 0 "
"SC_FV_SHOW 0 SC_FV_RARE 0 SC_FOG_FLAGS 1016832 1 97 1 15 1 4 0 0 1 0 0 0 1 0 1 0 1 1",
"0 sky_vs sky_fog_lean_ps 16 2 weatherTex 146 2 depthTex 74825 2 coverTex 74825 2 sceneTex 74898 2 seaMaskTex "
"74825 2 seaAfterTex 74825 2 seaFloorTex 74825 2 shapeTex 146 2 detailTex 146 2 overCloudTex 74898 2 overWhereTex "
"74898 2 stormCloudTex 74898 2 stormConvTex 74898 2 groundTex 74898 2 worldDepthTex 74825 2 heightTex 74825 16 "
"SC_FV_SURF 0 SC_FV_SHAFTS 0 SC_FV_RAIN 0 SC_FV_FLAKES 0 SC_FV_SNOW_LYING 0 SC_FV_WET 0 SC_FV_BOLT 0 "
"SC_FV_WIND_FOG 0 SC_FV_DEBUG 0 SC_FV_LAYER 0 SC_FV_SNOW_AIR 0 SC_FV_STORM 0 SC_FV_RAIN_CELLS 0 SC_FV_SHOW 0 "
"SC_FV_RARE 0 SC_FOG_FLAGS 1016832 1 97 1 15 1 4 0 0 1 0 0 0 1 0 1 0 1 1",
"0 sky_vs sky_fog_lean_ps 16 2 weatherTex 146 2 depthTex 74825 2 coverTex 74825 2 sceneTex 74898 2 seaMaskTex "
"74825 2 seaAfterTex 74825 2 seaFloorTex 74825 2 shapeTex 146 2 detailTex 146 2 overCloudTex 74898 2 overWhereTex "
"74898 2 stormCloudTex 74898 2 stormConvTex 74898 2 groundTex 74898 2 worldDepthTex 74825 2 heightTex 74825 16 "
"SC_FV_SHAFTS 0 SC_FV_RAIN 0 SC_FV_FLAKES 0 SC_FV_SNOW_LYING 0 SC_FV_WET 0 SC_FV_BOLT 0 SC_FV_WIND_FOG 0 "
"SC_FV_DEBUG 0 SC_FV_LAYER 0 SC_FV_SNOW_AIR 0 SC_FV_ROOMS 0 SC_FV_STORM 0 SC_FV_RAIN_CELLS 0 SC_FV_SHOW 0 "
"SC_FV_RARE 0 SC_FOG_FLAGS 1016832 1 97 1 15 1 4 0 0 1 0 0 0 1 0 1 0 1 1",
"0 sky_vs sky_fog_lean_ps 16 2 weatherTex 146 2 depthTex 74825 2 coverTex 74825 2 sceneTex 74898 2 seaMaskTex "
"74825 2 seaAfterTex 74825 2 seaFloorTex 74825 2 shapeTex 146 2 detailTex 146 2 overCloudTex 74898 2 overWhereTex "
"74898 2 stormCloudTex 74898 2 stormConvTex 74898 2 groundTex 74898 2 worldDepthTex 74825 2 heightTex 74825 13 "
"SC_FV_SURF 0 SC_FV_FLAKES 0 SC_FV_SNOW_LYING 0 SC_FV_BOLT 0 SC_FV_WIND_FOG 0 SC_FV_DEBUG 0 SC_FV_LAYER 0 "
"SC_FV_SNOW_AIR 0 SC_FV_ROOMS 0 SC_FV_RAIN_CELLS 0 SC_FV_SHOW 0 SC_FV_RARE 0 SC_FOG_FLAGS 16751616 1 97 1 15 1 4 "
"0 0 1 0 0 0 1 0 1 0 1 1",
"0 sky_vs sky_fog_lean_ps 16 2 weatherTex 146 2 depthTex 74825 2 coverTex 74825 2 sceneTex 74898 2 seaMaskTex "
"74825 2 seaAfterTex 74825 2 seaFloorTex 74825 2 shapeTex 146 2 detailTex 146 2 overCloudTex 74898 2 overWhereTex "
"74898 2 stormCloudTex 74898 2 stormConvTex 74898 2 groundTex 74898 2 worldDepthTex 74825 2 heightTex 74825 12 "
"SC_FV_SURF 0 SC_FV_FLAKES 0 SC_FV_SNOW_LYING 0 SC_FV_BOLT 0 SC_FV_WIND_FOG 0 SC_FV_DEBUG 0 SC_FV_SNOW_AIR 0 "
"SC_FV_ROOMS 0 SC_FV_RAIN_CELLS 0 SC_FV_SHOW 0 SC_FV_RARE 0 SC_FOG_FLAGS 16751616 1 97 1 15 1 4 0 0 1 0 0 0 1 0 1 "
"0 1 1",
"0 sky_vs sky_fog_lean_ps 16 2 weatherTex 146 2 depthTex 74825 2 coverTex 74825 2 sceneTex 74898 2 seaMaskTex "
"74825 2 seaAfterTex 74825 2 seaFloorTex 74825 2 shapeTex 146 2 detailTex 146 2 overCloudTex 74898 2 overWhereTex "
"74898 2 stormCloudTex 74898 2 stormConvTex 74898 2 groundTex 74898 2 worldDepthTex 74825 2 heightTex 74825 14 "
"SC_FV_SURF 0 SC_FV_FLAKES 0 SC_FV_SNOW_LYING 0 SC_FV_BOLT 0 SC_FV_WIND_FOG 0 SC_FV_DEBUG 0 SC_FV_LAYER 0 "
"SC_FV_SNOW_AIR 0 SC_FV_ROOMS 0 SC_FV_STORM 0 SC_FV_RAIN_CELLS 0 SC_FV_SHOW 0 SC_FV_RARE 0 SC_FOG_FLAGS 16751616 "
"1 97 1 15 1 4 0 0 1 0 0 0 1 0 1 0 1 1",
"0 sky_vs sky_fog_snow_out_ps 16 2 weatherTex 146 2 depthTex 74825 2 coverTex 74825 2 sceneTex 74898 2 seaMaskTex "
"74825 2 seaAfterTex 74825 2 seaFloorTex 74825 2 shapeTex 146 2 detailTex 146 2 overCloudTex 74898 2 overWhereTex "
"74898 2 stormCloudTex 74898 2 stormConvTex 74898 2 groundTex 74898 2 worldDepthTex 74825 2 heightTex 74825 17 "
"SC_FV_SURF 0 SC_FV_SHAFTS 0 SC_FV_RAIN 0 SC_FV_FLAKES 0 SC_FV_WET 0 SC_FV_SEA 0 SC_FV_BOLT 0 SC_FV_WIND_FOG 0 "
"SC_FV_DEBUG 0 SC_FV_LAYER 0 SC_FV_SNOW_AIR 0 SC_FV_ROOMS 0 SC_FV_GLOW 0 SC_FV_RAIN_CELLS 0 SC_FV_SHOW 0 "
"SC_FV_RARE 0 SC_FOG_FLAGS 16751616 2 97 0 15 97 0 15 0 0 1 0 1 0 1 1",
"0 sky_vs sky_fog_snow_read_ps 16 2 weatherTex 146 2 depthTex 74825 2 coverTex 74825 2 sceneTex 74898 2 "
"seaMaskTex 74825 2 seaAfterTex 74825 2 seaFloorTex 74825 2 shapeTex 146 2 detailTex 146 2 overCloudTex 74898 2 "
"overWhereTex 74898 2 stormCloudTex 74898 2 stormConvTex 74898 2 groundTex 74898 2 worldDepthTex 74825 2 "
"heightTex 74825 12 SC_FV_SURF 0 SC_FV_RAIN 0 SC_FV_SNOW_LYING 0 SC_FV_BOLT 0 SC_FV_WIND_FOG 0 SC_FV_DEBUG 0 "
"SC_FV_LAYER 0 SC_FV_ROOMS 0 SC_FV_RAIN_CELLS 0 SC_FV_SHOW 0 SC_FV_RARE 0 SC_FOG_FLAGS 16751616 1 97 1 15 1 4 0 0 "
"1 0 0 0 1 0 1 0 1 1",
"0 sky_vs sky_fog_snow_read_ps 16 2 weatherTex 146 2 depthTex 74825 2 coverTex 74825 2 sceneTex 74898 2 "
"seaMaskTex 74825 2 seaAfterTex 74825 2 seaFloorTex 74825 2 shapeTex 146 2 detailTex 146 2 overCloudTex 74898 2 "
"overWhereTex 74898 2 stormCloudTex 74898 2 stormConvTex 74898 2 groundTex 74898 2 worldDepthTex 74825 2 "
"heightTex 74825 13 SC_FV_SURF 0 SC_FV_RAIN 0 SC_FV_FLAKES 0 SC_FV_SNOW_LYING 0 SC_FV_BOLT 0 SC_FV_WIND_FOG 0 "
"SC_FV_DEBUG 0 SC_FV_LAYER 0 SC_FV_ROOMS 0 SC_FV_RAIN_CELLS 0 SC_FV_SHOW 0 SC_FV_RARE 0 SC_FOG_FLAGS 16751616 1 "
"97 1 15 1 4 0 0 1 0 0 0 1 0 1 0 1 1",
"0 sky_vs sky_fog_snow_out_ps 16 2 weatherTex 146 2 depthTex 74825 2 coverTex 74825 2 sceneTex 74898 2 seaMaskTex "
"74825 2 seaAfterTex 74825 2 seaFloorTex 74825 2 shapeTex 146 2 detailTex 146 2 overCloudTex 74898 2 overWhereTex "
"74898 2 stormCloudTex 74898 2 stormConvTex 74898 2 groundTex 74898 2 worldDepthTex 74825 2 heightTex 74825 18 "
"SC_FV_SURF 0 SC_FV_SHAFTS 0 SC_FV_RAIN 0 SC_FV_FLAKES 0 SC_FV_WET 0 SC_FV_SEA 0 SC_FV_BOLT 0 SC_FV_WIND_FOG 0 "
"SC_FV_DEBUG 0 SC_FV_LAYER 0 SC_FV_SNOW_AIR 0 SC_FV_ROOMS 0 SC_FV_GLOW 0 SC_FV_STORM 0 SC_FV_RAIN_CELLS 0 "
"SC_FV_SHOW 0 SC_FV_RARE 0 SC_FOG_FLAGS 16751616 2 97 0 15 97 0 15 0 0 1 0 1 0 1 1",
"0 sky_vs sky_fog_snow_read_ps 16 2 weatherTex 146 2 depthTex 74825 2 coverTex 74825 2 sceneTex 74898 2 "
"seaMaskTex 74825 2 seaAfterTex 74825 2 seaFloorTex 74825 2 shapeTex 146 2 detailTex 146 2 overCloudTex 74898 2 "
"overWhereTex 74898 2 stormCloudTex 74898 2 stormConvTex 74898 2 groundTex 74898 2 worldDepthTex 74825 2 "
"heightTex 74825 15 SC_FV_SURF 0 SC_FV_SHAFTS 0 SC_FV_RAIN 0 SC_FV_SNOW_LYING 0 SC_FV_BOLT 0 SC_FV_WIND_FOG 0 "
"SC_FV_DEBUG 0 SC_FV_LAYER 0 SC_FV_ROOMS 0 SC_FV_GLOW 0 SC_FV_STORM 0 SC_FV_RAIN_CELLS 0 SC_FV_SHOW 0 SC_FV_RARE "
"0 SC_FOG_FLAGS 16751616 1 97 1 15 1 4 0 0 1 0 0 0 1 0 1 0 1 1",
"0 sky_vs sky_fog_snow_read_ps 16 2 weatherTex 146 2 depthTex 74825 2 coverTex 74825 2 sceneTex 74898 2 "
"seaMaskTex 74825 2 seaAfterTex 74825 2 seaFloorTex 74825 2 shapeTex 146 2 detailTex 146 2 overCloudTex 74898 2 "
"overWhereTex 74898 2 stormCloudTex 74898 2 stormConvTex 74898 2 groundTex 74898 2 worldDepthTex 74825 2 "
"heightTex 74825 12 SC_FV_SURF 0 SC_FV_RAIN 0 SC_FV_FLAKES 0 SC_FV_SNOW_LYING 0 SC_FV_BOLT 0 SC_FV_WIND_FOG 0 "
"SC_FV_DEBUG 0 SC_FV_ROOMS 0 SC_FV_RAIN_CELLS 0 SC_FV_SHOW 0 SC_FV_RARE 0 SC_FOG_FLAGS 16751616 1 97 1 15 1 4 0 0 "
"1 0 0 0 1 0 1 0 1 1",
