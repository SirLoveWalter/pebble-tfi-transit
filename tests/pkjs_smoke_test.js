"use strict";

var assert = require("assert");
var http = require("http");
var https = require("https");
var zlib = require("zlib");
var urlMod = require("url");

// Minimal XHR polyfill for running ES5 PKJS modules under Node.js
global.XMLHttpRequest = function () {
  this.readyState = 0;
  this.status = 0;
  this.responseType = "";
  this.response = null;
  this.responseText = "";
  this.timeout = 8000;
  this._headers = {};
  this._method = "GET";
  this._url = "";
  this.onreadystatechange = null;
  this.ontimeout = null;
  this.onerror = null;
};

global.XMLHttpRequest.prototype.open = function (method, url) {
  this._method = method;
  this._url = url;
};

global.XMLHttpRequest.prototype.setRequestHeader = function (k, v) {
  this._headers[k] = v;
};

global.XMLHttpRequest.prototype.send = function (body) {
  var self = this;
  var parsed = urlMod.parse(this._url);
  var lib = parsed.protocol === "https:" ? https : http;
  var headers = Object.assign({}, this._headers);
  if (body) {
    headers["Content-Length"] = Buffer.byteLength(body);
  }
  var req = lib.request({
    hostname: parsed.hostname,
    port: parsed.port,
    path: parsed.path,
    method: this._method,
    headers: headers,
    timeout: this.timeout
  }, function (res) {
    var chunks = [];
    res.on("data", function (c) { chunks.push(c); });
    res.on("end", function () {
      var raw = Buffer.concat(chunks);
      var enc = String(res.headers["content-encoding"] || "").toLowerCase();
      if (enc === "gzip") {
        raw = zlib.gunzipSync(raw);
      } else if (enc === "deflate") {
        raw = zlib.inflateSync(raw);
      }
      self.status = res.statusCode;
      if (self.responseType === "arraybuffer") {
        self.response = raw.buffer.slice(raw.byteOffset, raw.byteOffset + raw.byteLength);
      } else {
        self.responseText = raw.toString("utf8");
        self.response = self.responseText;
      }
      self.readyState = 4;
      if (self.onreadystatechange) self.onreadystatechange();
    });
  });
  req.on("timeout", function () {
    req.destroy();
    if (self.ontimeout) self.ontimeout();
  });
  req.on("error", function () {
    if (self.onerror) self.onerror();
  });
  if (body) req.write(body);
  req.end();
};

var mapData = require("../src/pkjs/map_data");
var transit = require("../src/pkjs/transit_api");
var dests = require("../src/pkjs/destinations");
var configPage = require("../src/pkjs/config_page");

function readI16(buf, off) {
  var v = buf[off] | (buf[off + 1] << 8);
  return (v & 0x8000) ? (v - 0x10000) : v;
}

console.log("=== 1. Unit Tests ===");

// Ireland DST tests (2026: DST Mar 29 01:00Z -> Oct 25 01:00Z)
assert.strictEqual(transit.formatDublinClock("2026-12-06T23:15:00Z"), "23:15", "Winter GMT");
assert.strictEqual(transit.formatDublinClock("2026-07-15T14:30:00Z"), "15:30", "Summer IST +1h");
assert.strictEqual(transit.formatDublinClock("2026-03-29T00:45:00Z"), "00:45", "Before Mar DST");
assert.strictEqual(transit.formatDublinClock("2026-03-29T01:15:00Z"), "02:15", "After Mar DST");

// Polyline precision 6 decode test (Dublin sample)
var poly = mapData.decodePolyline("mhcwdBbp~|Ju@V", 6);
assert(poly.length >= 2, "Polyline decoded >= 2 points");
assert(poly[0].lat > 53.0 && poly[0].lat < 54.0, "Dublin latitude range");
assert(poly[0].lon < -6.0 && poly[0].lon > -7.0, "Dublin longitude range");

// Binary packers round-trip matching comms.c
var stopBlobs = mapData.packMapStopsBlob([
  { name: "O'Connell St", lat: 53.3508, lon: -6.2603, mode: 0, etaMins: 3, nearbyIdx: 0 },
  { name: "Tara Street", lat: 53.3470, lon: -6.2542, mode: 1, etaMins: 0, nearbyIdx: 1 }
], 53.3498, -6.2603);
assert.strictEqual(stopBlobs.length, 1);
var sb = stopBlobs[0];
assert.strictEqual(sb[0], 2, "2 stops packed");
var dx0 = readI16(sb, 1);
var dy0 = readI16(sb, 3);
assert(Math.abs(dx0) < 5 && dy0 > 90 && dy0 < 130, "Stop 0 dy ~ 111m North");
assert.strictEqual(sb[5], 0, "Stop 0 mode bus");
assert.strictEqual(sb[6], 3, "Stop 0 eta 3m");
assert.strictEqual(sb[7], 0, "Stop 0 nearbyIdx 0");

var vehBlobs = mapData.packVehiclesBlob([
  { lat: 53.3480, lon: -6.2580, mode: 0, heading: 180, delayMin: 2, isLive: true, route: "39A", dest: "Ongar" }
], 53.3498, -6.2603);
assert.strictEqual(vehBlobs[0][0], 1, "1 vehicle packed");
assert.strictEqual(vehBlobs[0][6], 90, "heading 180/2 = 90");

var roadBlobs = mapData.packRoadsChunks([
  { kind: 3, pts: [{ lat: 53.347, lon: -6.265 }, { lat: 53.347, lon: -6.255 }] }
], 53.3498, -6.2603);
assert.strictEqual(roadBlobs[0][0], 1, "1 road poly");
assert.strictEqual(roadBlobs[0][1], 3, "kind WATER");
assert.strictEqual(roadBlobs[0][2], 2, "2 vertices");

// sampleRouteByLegs + packRoutePolyBlob exact index preservation
var mockPts = function (n, lat0) {
  var a = [];
  for (var i = 0; i < n; i++) a.push({ lat: lat0 + i * 0.0002, lon: -6.2603 });
  return a;
};
var sampledLegs = mapData.sampleRouteByLegs([
  { mode: 4, pts: mockPts(25, 53.340) },
  { mode: 0, pts: mockPts(120, 53.345) },
  { mode: 4, pts: mockPts(18, 53.370) }
], 80);
assert(sampledLegs.pts.length <= 80 && sampledLegs.pts.length >= 40, "sampleRouteByLegs uses budget <= 80");
assert.strictEqual(sampledLegs.ranges.length, 3, "3 leg ranges returned");
assert.strictEqual(sampledLegs.ranges[0].start, 0, "Leg 0 starts at 0");
assert.strictEqual(sampledLegs.ranges[0].start + sampledLegs.ranges[0].count,
                   sampledLegs.ranges[1].start, "Leg 0..1 contiguous");
assert.strictEqual(sampledLegs.ranges[1].start + sampledLegs.ranges[1].count,
                   sampledLegs.ranges[2].start, "Leg 1..2 contiguous");
assert.strictEqual(sampledLegs.ranges[2].start + sampledLegs.ranges[2].count,
                   sampledLegs.pts.length, "All sampled points accounted for");
assert(sampledLegs.ranges[0].count >= 14, "Walking leg preserves >= 14 pts");
var routeChunks = mapData.packRoutePolyBlob(sampledLegs.pts, 53.3498, -6.2603);
assert.strictEqual(routeChunks.length, 1, "80pts fits in 1 BLE chunk");
assert(routeChunks[0].length <= 760, "Route poly chunk <= 760B");
assert.strictEqual(routeChunks[0][0], sampledLegs.pts.length, "packRoutePolyBlob keeps exact <=80 pt count");

// Destinations, settings (including pastMinutes = 0 preservation), saved stops & config URL
var dlist = dests.getDestinationsWithDistance(53.3498, -6.2603);
assert(dlist.length >= 3, "Default Dublin destinations present");
assert.strictEqual(dests.getSettings().pastMinutes, 5, "Default pastMinutes is 5");
dests.saveSettings({ locationMode: "auto", pastMinutes: 0 });
assert.strictEqual(dests.getSettings().pastMinutes, 0, "pastMinutes 0 preserved");
dests.saveSettings({ locationMode: "auto", pastMinutes: 5 });

// Saved stops CRUD unit tests
assert.deepStrictEqual(dests.loadSavedStops(), [], "Default saved stops list is empty");
for (var si = 0; si < 9; si++) {
  dests.addSavedStop({
    stopId: "S_" + si,
    stopName: "Stop " + si,
    stopCode: String(100 + si),
    mode: 0,
    lat: 53.34 + si * 0.005,
    lon: -6.26
  });
}
assert.strictEqual(dests.loadSavedStops().length, 8, "Saved stops capped at MAX_SAVED_STOPS (8)");
dests.addSavedStop({
  stopId: "S_8",
  stopName: "Stop 8 Updated",
  stopCode: "108",
  mode: 0,
  lat: 53.38,
  lon: -6.26
});
assert.strictEqual(dests.loadSavedStops().length, 8, "Duplicate saved stop deduplicated");
assert.strictEqual(dests.isStopSaved("S_8", "Stop 8", 53.38, -6.26), true, "isStopSaved matches by stopId");
assert.strictEqual(dests.isStopSaved("", "Stop 8", 53.38, -6.26), true, "isStopSaved matches by coords+name");
dests.removeSavedStop("S_8", "Stop 8", 53.38, -6.26);
assert.strictEqual(dests.isStopSaved("S_8", "Stop 8", 53.38, -6.26), false, "Removed stop no longer saved");
var savedForCfg = dests.loadSavedStops();
var cfgUrl = configPage.buildConfigUrl(dlist, dests.getSettings(), savedForCfg);
assert(cfgUrl.indexOf("data:text/html;charset=utf-8,") === 0, "Config data URL valid");
var cfgHtml = decodeURIComponent(cfgUrl);
assert(cfgHtml.indexOf("pastMins") >= 0, "Config page includes pastMins field");
assert(cfgHtml.indexOf("stopList") >= 0 && cfgHtml.indexOf("Saved Stops") >= 0, "Config page includes Saved Stops section");
dests.saveSavedStops([]);

console.log("Unit tests passed!");
console.log("=== 2. Live Irish API Integration Tests ===");

var pending = 8;
function doneOne(label) {
  console.log("[PASS]", label);
  pending--;
  if (pending === 0) {
    console.log("ALL SMOKE TESTS PASSED!");
    process.exit(0);
  }
}

// A. Dublin Nearby Stops + Stop Detail (both pastMinutes=5 and pastMinutes=0)
transit.fetchNearbyStops(53.3498, -6.2603, 900, function (err, res) {
  assert(!err && res, "Dublin nearby error: " + err);
  assert(res.nearby.length >= 4, "Expected >=4 Dublin nearby stops, got " + res.nearby.length);
  for (var i = 1; i < res.nearby.length; i++) {
    assert(res.nearby[i].distanceM >= res.nearby[i - 1].distanceM, "Strictly proximity-sorted");
  }
  console.log("  Dublin top 3:", res.nearby.slice(0, 3).map(function (s) {
    return s.stopName + " (" + s.distanceM + "m, " + s.route + " in " + s.etaMins + "m)";
  }));

  var first = res.nearby[0];
  transit.fetchStopDetail(first.stopId, first.lat, first.lon, first.stopName, 53.3498, -6.2603, 5,
    function (dErr, det) {
      assert(!dErr && det, "Stop detail error: " + dErr);
      assert(det.stopName.length > 0, "Stop detail has name");
      assert(det.walkMin >= 1, "Stop detail has walkMin >= 1");
      var pastCount = det.items.filter(function (x) { return x.etaMins < 0 && x.etaMins > -999; }).length;
      console.log("  Stop detail (5m lookback):", det.stopName, det.walkMin + "m walk",
                  "departures:", det.items.length, "past:", pastCount);

      transit.fetchStopDetail(first.stopId, first.lat, first.lon, first.stopName, 53.3498, -6.2603, 0,
        function (dErr0, det0) {
          assert(!dErr0 && det0, "Stop detail (0m) error: " + dErr0);
          var badPast = det0.items.filter(function (x) { return x.etaMins < 0 && x.etaMins > -999; });
          assert.strictEqual(badPast.length, 0, "pastMinutes=0 must exclude negative past departures");
          doneOne("Dublin Nearby + Stop Detail");
        });
    });

  // G. Saved Stops live summary & strict proximity sorting (pass far stop before near stop)
  var nearSaved = { stopId: first.stopId, stopName: first.stopName, mode: first.mode, lat: first.lat, lon: first.lon };
  var farSaved = { stopId: "", stopName: "Heuston Station", mode: 1, lat: 53.3464, lon: -6.2925 };
  transit.fetchSavedStopsLive([farSaved, nearSaved], 53.3498, -6.2603, function (sErr, liveSaved) {
    assert(!sErr && Array.isArray(liveSaved), "Saved stops live error: " + sErr);
    assert.strictEqual(liveSaved.length, 2, "Expected 2 live saved stops");
    assert(liveSaved[0].distanceM <= liveSaved[1].distanceM,
           "Saved stops must be sorted ascending by proximity");
    assert(liveSaved[0].stopName.length > 0 && liveSaved[1].stopName.length > 0,
           "Saved stops have valid stop names");
    console.log("  Saved stops (nearest -> farthest):", liveSaved.map(function (x) {
      return x.stopName + " (" + x.distanceM + "m, route " + (x.route || "--") + ", eta " + x.etaMins + "m)";
    }));
    doneOne("Saved Stops Live Proximity Sync");
  });
});

// B. Cork Nearby Stops (all-Ireland coverage check)
transit.fetchNearbyStops(51.8985, -8.4756, 900, function (err, res) {
  assert(!err && res, "Cork nearby error: " + err);
  assert(res.nearby.length >= 3, "Expected >=3 Cork nearby stops, got " + res.nearby.length);
  console.log("  Cork top 2:", res.nearby.slice(0, 2).map(function (s) {
    return s.stopName + " (" + s.distanceM + "m)";
  }));
  doneOne("Cork Nearby Stops");
});

// C. Public Transport Directions (O'Connell St -> Heuston Station)
transit.fetchDirections(53.3498, -6.2603, 53.3464, -6.2925, 0, function (err, dir) {
  assert(!err && dir, "Directions error: " + err);
  assert(dir.legs.length >= 1, "At least 1 leg");
  assert(dir.routePts.length >= 2, "Route polyline decoded");
  assert(dir.departTime && dir.departTime.indexOf(":") > 0, "Expected departTime");
  assert(dir.arriveTime && dir.arriveTime.indexOf(":") > 0, "Expected arriveTime");
  for (var li = 0; li < dir.legs.length; li++) {
    var lg = dir.legs[li];
    assert(typeof lg.fromLat === "number" && typeof lg.fromLon === "number", "Leg has origin coords");
    assert(Array.isArray(lg.pts) && lg.pts.length >= 2, "Leg has pts array");
  }
  var sampledDir = mapData.sampleRouteByLegs(dir.legs, 80);
  assert(sampledDir.pts.length >= 2 && sampledDir.pts.length <= 80, "Sampled route within 80pt cap");
  assert.strictEqual(sampledDir.ranges.length, dir.legs.length, "Range per leg");
  console.log("  Directions:", dir.totalMin + "m", dir.departTime + " -> " + dir.arriveTime,
              "legs:", dir.legs.length, "poly pts:", dir.routePts.length,
              "sampled:", sampledDir.pts.length);
  doneOne("Dublin Public Transport Directions");
});

// D. Live Vehicles (Bustimes + Irish Rail)
transit.fetchLiveVehicles(53.3498, -6.2603, 1500, "", function (err, vehs) {
  assert(!err && Array.isArray(vehs), "Live vehicles error: " + err);
  console.log("  Live vehicles near Dublin center:", vehs.length,
              vehs.slice(0, 3).map(function (v) { return v.route + "->" + v.dest; }));
  doneOne("Live Vehicles (Bustimes + Irish Rail)");
});

// E. Vector Map Geometry (Dublin River Liffey filled water/parks + detailed roads)
mapData.fetchMapRoads(53.3498, -6.2603, 750, function (err, polys, meta) {
  assert(!err && Array.isArray(polys), "Map roads error: " + err);
  assert(polys.length >= 20, "Expected >=20 detailed map primitives in Dublin, got " + polys.length);
  var areaPolys = polys.filter(function (p) { return p.kind === 6 || p.kind === 7; });
  assert(areaPolys.length >= 1, "Expected filled water/park polygons in Dublin");
  var chunks = mapData.packRoadsChunks(polys, 53.3498, -6.2603);
  for (var c = 0; c < chunks.length; c++) {
    assert(chunks[c].length <= 780, "Road chunk packed under 780B BLE budget");
  }
  console.log("  Dublin vector primitives:", polys.length, "areas:", areaPolys.length,
              "chunks:", chunks.length, "bytes0:", chunks[0].length, "spanM:", meta && meta.spanM);
  doneOne("Dublin High-Detail Vector Map");
});

// F. Limerick Henry St -> Colbert Station Map Tap & High-Detail Map Regression
transit.fetchMapStopsOnly(52.6600, -8.6311, 900, function (err, res) {
  assert(!err && res && Array.isArray(res.mapStops), "Limerick mapStopsOnly error: " + err);
  assert(res.mapStops.length > 12 && res.mapStops.length <= 40,
         "Expected 13..40 stops in Limerick, got " + res.mapStops.length);
  for (var i = 0; i < res.mapStops.length; i++) {
    assert.strictEqual(res.mapStops[i].nearbyIdx, -1, "fetchMapStopsOnly must set nearbyIdx = -1");
  }
  var colbert = res.mapStops.find(function (s) {
    return s.name.toLowerCase().indexOf("colbert") >= 0 && s.mode === 1;
  }) || res.mapStops.find(function (s) {
    return s.name.toLowerCase().indexOf("colbert") >= 0;
  });
  assert(colbert, "Colbert Station visible within 40 map stops from Henry St");
  transit.fetchStopDetail(null, colbert.lat, colbert.lon, colbert.name, 52.6600, -8.6311, 5,
    function (dErr, det) {
      assert(!dErr && det, "Colbert stop detail error: " + dErr);
      assert(det.stopName.toLowerCase().indexOf("colbert") >= 0,
             "Expected Colbert details, got: " + det.stopName);
      mapData.fetchMapRoads(52.6600, -8.6311, 900, function (rErr, lPolys) {
        assert(!rErr && Array.isArray(lPolys), "Limerick map roads error: " + rErr);
        assert(lPolys.length >= 30 && lPolys.length <= 160,
               "Expected 30..160 Limerick map polys, got " + lPolys.length);
        var chunks = mapData.packRoadsChunks(lPolys, 52.6600, -8.6311);
        for (var c = 0; c < chunks.length; c++) {
          assert(chunks[c].length <= 780, "Limerick road chunk <= 780B");
        }
        console.log("  Limerick Colbert resolved:", det.stopName, "| polys:", lPolys.length,
                    "chunks:", chunks.length);
        doneOne("Limerick Colbert Tap + Dense Map");
      });
    });
});

// H. Seamless Tile-Edge, Non-Stale Pan Shift, & Multi-Zoom Coverage
function countQuads(polys, cLat, cLon) {
  var q = { NW: 0, NE: 0, SW: 0, SE: 0 };
  for (var i = 0; i < polys.length; i++) {
    var p = polys[i];
    if (!p.pts || !p.pts.length) continue;
    var sx = 0, sy = 0;
    for (var j = 0; j < p.pts.length; j++) {
      var m = mapData.latLonToMeters(p.pts[j].lat, p.pts[j].lon, cLat, cLon);
      sx += m.dx;
      sy += m.dy;
    }
    var cx = sx / p.pts.length;
    var cy = sy / p.pts.length;
    q[(cy >= 0 ? "N" : "S") + (cx >= 0 ? "E" : "W")]++;
  }
  return q;
}

mapData.fetchMapRoads(52.6606, -8.6318, 900, function (err1, p1, meta1) {
  assert(!err1 && Array.isArray(p1), "Limerick z14 map error: " + err1);
  assert(meta1 && meta1.zoom === 14 && meta1.spanM >= 680, "Expected z=14 and spanM>=680");
  var westCount = 0;
  var eastCount = 0;
  for (var i = 0; i < p1.length; i++) {
    var pts = p1[i].pts;
    var hasW = pts.some(function (pt) { return pt.lon < -8.63525; });
    var hasE = pts.some(function (pt) { return pt.lon >= -8.63525; });
    if (hasW) westCount++;
    if (hasE) eastCount++;
  }
  assert(westCount >= 5 && eastCount >= 20,
         "Expected polys on both sides of Limerick tile seam (-8.63525), got W=" + westCount + " E=" + eastCount);
  var q1 = countQuads(p1, 52.6606, -8.6318);
  assert(q1.NW >= 3 && q1.NE >= 3 && q1.SW >= 3 && q1.SE >= 3,
         "Expected >=3 polys in every quadrant at Limerick z14: " + JSON.stringify(q1));

  // Shift 280m SW (previously trapped by coarse _roadCache cell)
  mapData.fetchMapRoads(52.6588, -8.6345, 900, function (err2, p2, meta2) {
    assert(!err2 && Array.isArray(p2) && p2.length >= 30, "Shifted point map error");
    assert(meta2 && meta2.zoom === 14, "Shifted point uses z=14");
    var q2 = countQuads(p2, 52.6588, -8.6345);
    assert(q2.NW >= 3 && q2.NE >= 3 && q2.SW >= 3 && q2.SE >= 3,
           "Expected >=3 polys in all quads after 280m shift: " + JSON.stringify(q2));

    // Multi-zoom Z2 (r=1400 -> z=13) and Z3 (r=2600 -> z=12)
    mapData.fetchMapRoads(52.6606, -8.6318, 1400, function (err3, p3, meta3) {
      assert(!err3 && Array.isArray(p3) && p3.length >= 40, "z13 map error");
      assert(meta3 && meta3.zoom === 13 && meta3.spanM >= 1200, "Expected z=13 for r=1400");
      var q3 = countQuads(p3, 52.6606, -8.6318);
      assert(q3.NW >= 3 && q3.NE >= 3 && q3.SW >= 3 && q3.SE >= 3,
             "Expected >=3 polys in all quads at z13: " + JSON.stringify(q3));
      var c3 = mapData.packRoadsChunks(p3, 52.6606, -8.6318);
      for (var k3 = 0; k3 < c3.length; k3++) assert(c3[k3].length <= 780, "z13 chunk <= 780B");

      mapData.fetchMapRoads(52.6606, -8.6318, 2600, function (err4, p4, meta4) {
        assert(!err4 && Array.isArray(p4) && p4.length >= 40, "z12 map error");
        assert(meta4 && meta4.zoom === 12 && meta4.spanM >= 2200, "Expected z=12 for r=2600");
        var q4 = countQuads(p4, 52.6606, -8.6318);
        assert(q4.NW >= 3 && q4.NE >= 3 && q4.SW >= 3 && q4.SE >= 3,
               "Expected >=3 polys in all quads at z12: " + JSON.stringify(q4));
        var c4 = mapData.packRoadsChunks(p4, 52.6606, -8.6318);
        for (var k4 = 0; k4 < c4.length; k4++) assert(c4[k4].length <= 780, "z12 chunk <= 780B");
        console.log("  Seamless seam W/E:", westCount + "/" + eastCount, "z14:", q1, "z13:", q3, "z12:", q4);
        doneOne("Seamless Tile-Edge & Multi-Zoom Map Coverage");
      });
    });
  });
});
