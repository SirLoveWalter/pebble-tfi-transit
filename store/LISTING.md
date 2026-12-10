# Pebble App Store Submission Guide — TFI Transit

Everything needed to publish **TFI Transit** to the Pebble / Rebble App Store via the `pebble publish` CLI or the Web Dashboard.

## Store Metadata

| Field | Value |
|---|---|
| **App Title** | `TFI Transit` |
| **App UUID** | `30dbb107-7f6c-4955-957f-cce0827ee175` |
| **Version** | `0.6.3` |
| **Category** | `daily` (**Daily**) *(alternative: `tools` — Tools & Utilities)* |
| **Supported Platforms** | `emery` (Pebble Time 2, 200×228), `basalt` (Pebble Time / Time Steel, 144×168) |
| **Capabilities** | `location`, `configurable` |
| **Internet Domains** | `api.transitous.org`, `bustimes.org`, `api.irishrail.ie`, `api.nationaltransport.ie`, `tiles.openfreemap.org` |
| **Source Code URL** | `https://github.com/SirLoveWalter/pebble-tfi-transit` |
| **Website URL** | `https://github.com/SirLoveWalter/pebble-tfi-transit` |
| **Watch Bundle (`.pbw`)** | `releases/pebble-tfi-transit-v0.6.3.pbw` |

## Graphic Assets

| Asset | File | Dimensions |
|---|---|---|
| **Icon Large (Store Listing)** | `store/icon_large_144x144.png` | `144×144` PNG |
| **Icon Small (Store Grid)** | `store/icon_small_80x80.png` | `80×80` PNG |
| **High-Res Source Icon** | `store/icon_512x512.png` | `512×512` PNG |
| **Marketing Banner** | `store/banner_720x320.png` | `720×320` PNG |
| **Pebble Time 2 Screenshots (5 max)** | `store/screenshots/emery_01_landing.png` … `emery_05_directions.png` | `200×228` PNG |
| **Pebble Time Screenshots (5 max)** | `store/screenshots/basalt_01_landing.png` … `basalt_05_directions.png` | `144×168` PNG |
| **Extra Screenshots (Optional)** | `store/extra/emery_06_walk_map.png`, `store/extra/emery_07_full_route_map.png` | `200×228` PNG |

## Store Description (`store/description.txt` — 1,537 / 1,600 chars)

```text
Live Irish public transport tracker, interactive vector map, and journey planner for Pebble Time 2 and Pebble Time — covering Dublin Bus, Go-Ahead Ireland, Bus Éireann, Luas, DART, and Irish Rail across all of Ireland.

WHAT YOU CAN DO
• See nearby bus, Luas & train stops sorted by distance with big route badges and live arrival minutes (in red when delayed)
• View an interactive vector map with streets, rivers, rail & Luas lines, stop pins, and live moving vehicles
• Open any stop's full timetable, including past departures from the last 5 minutes (customizable 0–60 min in Settings)
• Save favourite stops for quick proximity-sorted ETAs and map highlighting
• Save destinations and get step-by-step transit directions with live Depart/Arrive times and route maps
• Search any stop, station, or place in Ireland via the Pebble Settings page

HOW TO NAVIGATE
• Home: DOWN scrolls nearby stops, UP opens Saved, and SELECT expands the map full-screen
• Full-Screen Map: Drag on Time 2 to pan, tap any stop/vehicle for live info, UP/DOWN to zoom, SELECT on a tapped stop for ETAs (or to re-center)
• Stop Details: UP/DOWN scrolls departures; SELECT expands delay/origin info or saves/removes the stop at the bottom
• Saved: Nearest saved stops sit at the bottom above destinations and Save Current Location — press SELECT for ETAs or directions
• Directions: SELECT on Walk zooms the map to that walk; SELECT on a transit leg opens that stop's ETAs; Show full route shows the whole trip
• Refresh anywhere: Shake twice or hold SELECT
```

## Option A — Publish via GitHub Actions OIDC (Recommended)

`pebble publish` natively authenticates via GitHub Actions OIDC (`id-token: write`) without storing any long-lived tokens.

1. In the Pebble Developer Dashboard (`https://appstore-api.repebble.com/dashboard`) → **Settings → Publish from GitHub Actions**, register:
   - **Repository**: `SirLoveWalter/pebble-tfi-transit`
   - **Workflow file**: `publish-pebble.yml`
   - **Branch**: `main`
2. Trigger **Publish to Pebble App Store** from the repository's **Actions** tab on branch `main`, or via GitHub CLI:
   ```bash
   gh workflow run publish-pebble.yml --ref main
   ```

## Option B — Publish via Pebble CLI (`pebble publish`)

```bash
pebble login
pebble publish \
  --pbw releases/pebble-tfi-transit-v0.6.3.pbw \
  --name "TFI Transit" \
  --version 0.6.3 \
  --category daily \
  --source "https://github.com/SirLoveWalter/pebble-tfi-transit" \
  --description "$(cat store/description.txt)" \
  --icon-small store/icon_small_80x80.png \
  --icon-large store/icon_large_144x144.png \
  --screenshots store/screenshots/emery_*.png store/screenshots/basalt_*.png \
  --no-gif-all-platforms \
  --non-interactive \
  --is-published
```

## Option C — Upload via Web Dashboard

1. Open `https://appstore-api.repebble.com/dashboard` and sign in.
2. Create a new Watchapp with **Title** `TFI Transit`, **Category** `Daily`, **Source URL** `https://github.com/SirLoveWalter/pebble-tfi-transit`, and **Description** copied from `store/description.txt`.
3. Upload **Small Icon** (`store/icon_small_80x80.png`), **Large Icon** (`store/icon_large_144x144.png`), and **Marketing Banner** (`store/banner_720x320.png`).
4. In the **Emery** and **Basalt** asset collections, upload the matching 5 screenshots from `store/screenshots/`.
5. Upload `releases/pebble-tfi-transit-v0.6.3.pbw` as the release build (`0.6.3`) and publish.
