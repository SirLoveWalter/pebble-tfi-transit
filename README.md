# TFI Transit — Pebble Time 2 Watchapp

A modern **Pebble C + PebbleKit JS** public transport companion crafted specifically for **Pebble Time 2 (`emery`, 200×228 64-color touchscreen)** with graceful support for **Pebble Time / Time Steel (`basalt`)**, built in the iconic flat, high-contrast PebbleOS design language for public transport across **all of Ireland**.

---

## Features

- **Landing View (Top ⅓ Map + Bottom ⅔ Nearby List)**
  - Crisp 64-color vector map centered on your live GPS location (rivers, canals, major/minor roads, DART/railways, Luas tram tracks, bus/rail/tram stops, and live moving vehicles), framed with rounded bottom corners when focused for `SELECT` expansion and floating clock / scrolling city/town name HUD pills (moving cleanly to the bottom edge in **Saved**).
  - Proximity-ordered list of nearby bus, Luas, and train stops featuring large high-contrast route badges, stop names, headsigns, and real countdown minutes (`DUE now`, `6 min` — colored red when delayed), while showing your distance to any highlighted or tapped stop directly on the map.
- **Saved View (`UP` from Landing)**
  - Opens **Saved** in the top ⅔ of the screen (with the map in the bottom ⅓), split cleanly by a gray divider (with no section labels):
    - **Bottom section (first thing you arrive to)**: saved transit stops sorted by proximity to you (nearest stop selected at the bottom, farthest at the top of the stop section) with full live ETA countdowns, route badges, stop highlighting + distance pill on the map, and `SELECT` to jump straight into **Stop Detail**.
    - **Above the divider**: saved destinations in the order they were added, plus `+ Save Current Location` at the top. Press `SELECT` on any destination to plan real-time multimodal public transport directions across Ireland (Walk, Dublin Bus, Go-Ahead Ireland, Bus Éireann, Luas, DART, Irish Rail) with a Pebble Timeline leg breakdown and a pushable **Route Map** (`SELECT`).
  - Hold `SELECT` on the Directions screen to cycle between alternative route itineraries.
  - Manage saved stops & search for any station, street, or stop in Ireland via the Pebble mobile **Settings** page (`config_page.js`), or tap **Save stop** at the end of any **Stop Detail** screen.
- **Nearby Stop Selection & Full ETA Timetable (`DOWN` from Landing)**
  - Highlights nearby stops one by one while centering and halo-ringing the stop on the top ⅓ map.
  - Press `SELECT` to open the **Stop Detail** window with a single-line scrolling header + walking time (`Nm walk`), large matching route badges, past departures (default 5 min ago, configurable `0–60` min in **Settings**) alongside upcoming live/scheduled departures, expandable inline origin/delay details, and a **Save stop** button at the bottom.
- **Expanded Interactive Touch Map (`SELECT` from Landing)**
  - Expands the map smoothly to fill the full `200×228` Pebble Time 2 screen.
  - **Touch pan & tap** (`TouchService` on `emery`): drag smoothly around Ireland (auto-fetching new streets, stops, and live vehicles as you pan), and tap any stop or live bus/train marker to inspect its live callout card.
  - Press `SELECT` on a tapped stop to jump straight to its full ETA timetable, or `UP` / `DOWN` to zoom between street (`100m`) and district (`1km`) scales.

---

## Pebble Time 2 Controls

| Screen | `UP` | `SELECT` (Center) | `DOWN` | `BACK` | Touch (`emery`) |
|---|---|---|---|---|---|
| **Landing** | Open **Saved** (top ⅔) | Expand Full-Screen Interactive Map | Highlight & scroll Nearby List | Exit app | — |
| **Nearby List** | Previous stop / back to Landing | Open Stop Detail (Full ETAs) | Next nearby stop | Return to Landing | — |
| **Saved** | Older/farther item / Save Location | Open Stop Detail / Get Directions / Save Location | Newer/nearer item / back to Landing | Return to Landing | — |
| **Full Interactive Map** | Zoom In | Open tapped Stop ETAs / Re-center on GPS | Zoom Out | Return to Landing | Drag to pan · Tap pin for live info |
| **Stop Detail** | Scroll up | Toggle inline info / Save stop | Scroll down | Back | — |
| **Directions** | Scroll legs up | Open Full-Screen Route Map *(Hold: next option)* | Scroll legs down | Back | Drag & tap on Route Map |

---

## Architecture

- **Watch App (`src/c/`)**:
  - `main.c`: App lifecycle and AppMessage update routing.
  - `model.h` / `model.c`: Compact static `AppState`, `Persist` storage for saved stops & saved destinations, Ireland fixed-point coordinate projection, and semantic transit colors.
  - `comms.h` / `comms.c`: Queued AppMessage transport and bounds-checked binary blob deserialization.
  - `map_layer.h` / `map_layer.c`: Custom Pebble `Layer` rendering filled parks & rivers, roads, pedestrian paths, rail, tramways, route polylines, stops, live vehicle markers with directional headings & de-cluttered badges, and HUD overlays.
  - `main_window.h` / `main_window.c`: 4-mode animated layout state machine (`PropertyAnimation`) and `TouchService` pan/tap handler (`#ifdef PBL_TOUCH`).
  - `detail_window.h` / `detail_window.c`: Single-line scrolling stop header, past + upcoming departure schedule, inline details, and Save stop toggle.
  - `directions_window.h` / `directions_window.c`: Pebble Timeline leg list and touch-pannable Route Map sub-window.
- **Phone Companion (`src/pkjs/`)**:
  - `index.js`: Cached non-blocking geolocation, 2-tier priority AppMessage queue, rolling stop cache, and request routing.
  - `transit_api.js`: Transitous v5 GTFS-RT stops/stoptimes/journey planner, Bustimes.org live Ireland buses, Iarnród Éireann live trains, optional NTA GTFS-R v2 vehicle overlay, and pure-JS `Europe/Dublin` GMT/IST DST clock formatting.
  - `map_data.js`: Pure-ES5 OpenFreeMap MVT (`.pbf`) vector tile protobuf decoder (`transportation`, `waterway`, `water`, `landcover`, `park`) with O(1) layer skipping, Sutherland-Hodgman polygon clipper, Douglas-Peucker simplifier, polyline decoder, and Pebble binary packers.
  - `destinations.js` / `config_page.js`: Persistent saved destinations, Ireland-wide geocode search, city presets, and optional NTA API key settings UI.

---

## Building & Running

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
pebble emu-set-location --emulator emery --vnc 53.3498 -6.2603   # Dublin
# Or test Cork / Galway / Limerick:
# pebble emu-set-location --emulator emery --vnc 51.8985 -8.4756 # Cork
```

---

## Open Data Attributions

- **Public Transport Schedules, Stops & Routing**: [Transitous](https://transitous.org/sources/) (MOTIS 2 API) aggregating NTA / Transport for Ireland GTFS & GTFS-Realtime feeds.
- **Live Rail Positions**: [Iarnród Éireann (Irish Rail) Realtime API](https://api.irishrail.ie/realtime/).
- **Live Bus Positions**: [bustimes.org](https://bustimes.org/data) & optional [NTA Developer Portal](https://developer.nationaltransport.ie/) GTFS-R v2 API.
- **Streets, Waterways & Rail Geometry**: [OpenFreeMap](https://openfreemap.org/) & © [OpenStreetMap](https://www.openstreetmap.org/copyright) contributors.
