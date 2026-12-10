# TFI Transit — Pebble Time 2 Watchapp

![TFI Transit Banner](store/banner_720x320.png)

A modern **Pebble C + PebbleKit JS** public transport companion crafted specifically for **Pebble Time 2 (`emery`, 200×228 64-color touchscreen)** with full support for **Pebble Time / Time Steel (`basalt`)**, built in the iconic flat, high-contrast PebbleOS style for public transport across **all of Ireland** (Dublin Bus, Go-Ahead Ireland, Bus Éireann, Luas, DART, and Irish Rail).

---

## Features

- **Landing View (Top ⅓ Map + Bottom ⅔ Nearby List)**
  - Crisp 64-color multi-tile vector map centered on your live GPS location (rivers, canals, major/minor streets, parks, DART/railways, Luas tram tracks, stop pins, and moving buses & trains), framed with rounded bottom corners when focused for `SELECT` expansion and floating clock + scrolling city/town name HUD pills.
  - Proximity-ordered list of nearby bus, Luas, and train stops featuring large high-contrast route badges, stop names, headsigns, and real arrival countdown minutes (`DUE now`, `4 min` — highlighted red when delayed).
- **Saved View (`UP` from Landing)**
  - Opens **Saved** in the top ⅔ of the screen (moving the live map to the bottom ⅓ with distance pill highlighting):
    - **Bottom section (selected first)**: Saved stops ordered nearest-first (`0m` -> farthest) with live route badges, ETA countdowns, map halo highlights, and `SELECT` to open **Stop Detail**.
    - **Above the gray divider**: Saved destinations in added order plus `Save Current Location` at the top. Press `SELECT` on any destination for step-by-step multimodal Irish transit directions.
  - Manage saved stops & search for any station, street, or stop in Ireland via the Pebble mobile **Settings** page, or tap **Save stop** at the end of any **Stop Detail** screen.
- **Stop Details & Full Timetable (`DOWN` from Landing, then `SELECT`)**
  - Single-line scrolling header (`Name  Xm walk`), large route badges, departures from the past 5 minutes (`0–60` min configurable in **Settings**) plus upcoming live/scheduled departures, inline origin/delay drawer, and a **Save stop** / **Remove saved stop** toggle at the bottom.
- **Interactive Directions (`SELECT` on a Saved Destination)**
  - Border-aligned header displaying the destination name + live current-time pill on row 1, and `Depart: HH:MM` (left) + `Arrive: HH:MM` (right) on row 2.
  - Press `SELECT` on a **Walk** leg to zoom and center the route map directly on that walking path with green start and red end markers.
  - Press `SELECT` on a **transit stop leg** to open live departures for that boarding stop.
  - Select **Show full route** at the bottom to frame the entire journey on the vector map.
- **Expanded Interactive Touch Map (`SELECT` from Landing)**
  - Fills the screen with continuous cross-tile streets, parks, stops, and live vehicles.
  - Drag smoothly with `TouchService` (`emery`) across tiles (auto-loading streets, stops, and vehicles near edges and across zoom tiers), tap any stop or vehicle pin for live info, press `UP` / `DOWN` to zoom (`100m` to `1km`), or press `SELECT` to open a tapped stop's timetable (or re-center on GPS).
- **Double-Shake Refresh Anywhere**
  - Shake or tap the watch twice on **any screen** (Main, Saved, Full Map, Stop Details, or Directions) to refresh live data, matching long-pressing `SELECT`.

---

## Pebble Controls

| Screen | `UP` | `SELECT` (Center) | `DOWN` | `BACK` | Touch (`emery`) |
|---|---|---|---|---|---|
| **Landing** | Open **Saved** (top ⅔) | Expand Full-Screen Map *(Hold / Double-shake: refresh)* | Highlight & scroll Nearby List | Exit app | — |
| **Nearby List** | Previous stop / back to Landing | Open **Stop Detail** *(Hold / Double-shake: refresh)* | Next nearby stop | Return to Landing | — |
| **Saved** | Older destination / Save Location | Open **Stop Detail** / **Directions** / Save Location | Newer item / back to Landing | Return to Landing | — |
| **Full Interactive Map** | Zoom In | Open tapped Stop ETAs / Re-center on GPS | Zoom Out | Return to Landing | Drag to pan · Tap pin for live info |
| **Stop Detail** | Scroll up | Expand delay details / Save or remove stop *(Hold / Double-shake: refresh)* | Scroll down | Back | — |
| **Directions** | Scroll legs up | **Walk leg**: zoom walk map · **Transit leg**: stop ETAs · **Show full route**: full map *(Hold / Double-shake: refresh)* | Scroll legs down | Back | Drag & tap on Route Map |

---

## Screenshots & Store Kit

Store assets (`80×80` & `144×144` icons, `720×320` banner, copy-paste store description, and platform screenshots for `emery` and `basalt`) live under [`store/`](store/LISTING.md).

---

## Architecture

- **Watch App (`src/c/`)**:
  - `main.c`: Global minute tick service, double-shake accelerometer listener (`accel_tap_service_subscribe`), and AppMessage update routing.
  - `model.h` / `model.c`: Compact static `AppState`, `Persist` storage for saved stops & saved destinations, Ireland fixed-point projection, and transit colors.
  - `comms.h` / `comms.c`: Queued AppMessage transport and bounds-checked binary blob deserialization.
  - `map_layer.h` / `map_layer.c`: Custom Pebble `Layer` rendering filled parks & waterways, multi-tier roads, rail, Luas tramways, full & walking-leg route polylines, stops, live vehicles, and HUD overlays.
  - `main_window.h` / `main_window.c`: Animated 4-mode layout state machine (`PropertyAnimation`) and `TouchService` pan/tap handler (`#ifdef PBL_TOUCH`).
  - `detail_window.h` / `detail_window.c`: Single-line scrolling stop header, past + upcoming departures, inline info drawer, and Save stop toggle.
  - `directions_window.h` / `directions_window.c`: Live clock + Depart/Arrive header, interactive timeline leg list, per-leg stop detail launch, and touch-pannable Route Map.
- **Phone Companion (`src/pkjs/`)**:
  - `index.js`: Cached non-blocking geolocation, generation-guarded AppMessage queue, rolling stop cache, and request routing.
  - `transit_api.js`: Transitous v5 GTFS-RT stops/stoptimes/journey planner, Bustimes.org live Ireland buses, Iarnród Éireann live trains, optional NTA GTFS-R v2 vehicle overlay, and `Europe/Dublin` GMT/IST DST clock formatting.
  - `map_data.js`: Pure-ES5 OpenFreeMap MVT (`.pbf`) decoder, Cohen-Sutherland polyline clipper, segment stitcher, Douglas-Peucker simplifier, quadrant-balanced selector, leg route sampler, and Pebble binary packers.
  - `destinations.js` / `config_page.js`: Persistent saved destinations/stops, Ireland geocode search, city presets, lookback settings (`0–60` min), and optional NTA API key settings UI.

---

## Building & Testing

### Prerequisites
- [Pebble SDK & `pebble-tool`](https://developer.repebble.com/sdk/) (`SDK 4.44+`)
- Node.js 18+ (for `tests/pkjs_smoke_test.js`)

### Build `.pbw`
```bash
pebble build
```

### Run Tests (Unit + Live Ireland API Integration)
```bash
node tests/pkjs_smoke_test.js
```

### Run on Pebble Time 2 Emulator
```bash
pebble install --emulator emery --vnc
pebble emu-set-location --emulator emery 53.3498 -6.2603   # Dublin
# Or Cork / Limerick:
# pebble emu-set-location --emulator emery 51.8985 -8.4756 # Cork
# pebble emu-set-location --emulator emery 52.6606 -8.6318 # Limerick
```

---

## Open Data Attributions

- **Public Transport Schedules, Stops & Routing**: [Transitous](https://transitous.org/sources/) (MOTIS 2 API) aggregating NTA / Transport for Ireland GTFS & GTFS-Realtime feeds.
- **Live Rail Positions**: [Iarnród Éireann (Irish Rail) Realtime API](https://api.irishrail.ie/realtime/).
- **Live Bus Positions**: [bustimes.org](https://bustimes.org/data) & optional [NTA Developer Portal](https://developer.nationaltransport.ie/) GTFS-R v2 API.
- **Streets, Waterways & Rail Geometry**: [OpenFreeMap](https://openfreemap.org/) & © [OpenStreetMap](https://www.openstreetmap.org/copyright) contributors.
