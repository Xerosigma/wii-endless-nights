# Endless Nights — Design & Change Notes

Branch: `dev` (`Xerosigma/wii-endless-nights`)

## Pending Changes & Ideas

1. **Meat does not heal health:** Eating meat no longer restores health; only staying near the lit campfire regenerates health (meat remains for stamina/inventory).
2. **Time-of-day GX depth fog (`GX_SetFog`):** Use GX depth fog tinted to match the Dawn / Day / Dusk / Night palette and clear color so distant chunks blend cleanly; tune fog depth range per phase (generous in Day, tighter at Night).
3. **Jumping & 3D capsule colliders:** Add vertical state (`z`, `vz`, `half_height`, `grounded`) and gravity/jump integration without rewriting the existing collider architecture. Extend existing 2D capsule/circle checks with a vertical `[z_min, z_max]` overlap test (with step/coyote tolerance) and gate ground-only interactions/pickups on vertical proximity.

## Backlog

- **Circular 2D player fog:** Deferred in favor of `GX_SetFog`. Anchor: `split_blend == 0` -> camera/midpoint; `split_blend > 0` -> bias main toward `primary_idx`, render independent ring in PiP. Radius: `r = max(r_base * phase_scale, r_split_floor * split_blend)`. Alpha: `alpha = edge_alpha * lerp(1.0f, 0.75f, split_blend)`. Cost: single 2D pass per active viewport; zero extra camera state.
