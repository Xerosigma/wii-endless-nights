# Endless Nights — Design & Change Notes

Branch: `dev` (`Xerosigma/wii-endless-nights`)

## Pending Changes & Ideas

1. **Meat:** No health regen; campfire-only heal; stamina/inventory kept.
2. **GX depth fog (`GX_SetFog`):** Color = Dawn/Day/Dusk/Night clear tint; range scales Day (wide) -> Night (tight).
3. **3D capsule colliders & jump:** Add `z`, `vz`, `half_height`, `grounded` to existing colliders; 2D check + `[z_min, z_max]` overlap + step/coyote tolerance; gate ground interactions on `z`.
4. **Chunk elevation & auto-jump:** Seeded per-chunk `base_z`; brown cliff skirts on height deltas; auto-jump on `0 < delta_z <= max_auto_jump` (click/AI), fall on drop, clamp/block `> max_auto_jump`; resolve `z` relative to local `base_z`.
5. **Water pools:** Seeded 2-square union cutouts per chunk; recessed basin + cliff skirts drawn opaque first; single semi-transparent blue GX pass (`depth_write = GX_FALSE`, inset/flush to avoid z-fight, modulated by time-of-day/fog).
6. **Pool fish:** Cartoony black/near-black silhouettes, 1–6 per pool, seeded inside water bounds; drawn below the translucent blue water pass.

## Backlog

- **Circular 2D player fog:** `split_blend == 0` -> cam/mid; `> 0` -> bias `primary_idx` + PiP ring. `r = max(r_base * phase_scale, r_split_floor * split_blend)`. `alpha = edge_alpha * lerp(1.0f, 0.75f, split_blend)`. 1 pass/viewport; 0 extra cam state.
