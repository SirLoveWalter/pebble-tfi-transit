"use strict";

var transit = require("./transit_api");
var mapData = require("./map_data");
var dests = require("./destinations");
var configPage = require("./config_page");

var CMD_INIT_SYNC = 1;
var CMD_FETCH_MAP_REGION = 2;
var CMD_GET_STOP_DETAIL = 3;
var CMD_GET_DIRECTIONS = 4;
var CMD_SAVE_DESTINATION = 5;
var CMD_REFRESH_VEHICLES = 6;
var CMD_SAVE_STOP = 7;
var CMD_REFRESH_SAVED_STOPS = 8;

var RESP_LOCATION = 10;
var RESP_NEARBY_BEGIN = 11;
var RESP_NEARBY_ITEM = 12;
var RESP_DEST_BEGIN = 13;
var RESP_DEST_ITEM = 14;
var RESP_MAP_STOPS_BLOB = 15;
var RESP_VEHICLES_BLOB = 16;
var RESP_ROADS_BLOB = 17;
var RESP_DETAIL_HEADER = 18;
var RESP_DETAIL_ITEM = 19;
var RESP_DIR_HEADER = 20;
var RESP_DIR_LEG = 21;
var RESP_ROUTE_POLY = 22;
var RESP_STATUS = 23;
var RESP_SAVED_STOP_BEGIN = 24;
var RESP_SAVED_STOP_ITEM = 25;

var LAST_LOC_KEY = "tfi_last_loc_v1";

var currentAnchor = {
  lat: 53.3498,
  lon: -6.2603,
  area: "Dublin",
  gpsLive: false
};
var cachedNearby = [];
var cachedMapStops = [];
var recentMapStops = [];
var lastDetailStop = null;

// 2-tier priority FIFO AppMessage queue (user taps & map primitives jump ahead of background blobs)
var highQueue = [];
var normalQueue = [];
var activeQueue = null;
var sending = false;

function pumpQueue() {
  if (sending) return;
  var q = (highQueue.length > 0) ? highQueue : ((normalQueue.length > 0) ? normalQueue : null);
  if (!q) return;
  var item = q[0];
  activeQueue = q;
  sending = true;
  Pebble.sendAppMessage(
    item.msg,
    function () {
      sending = false;
      if (activeQueue && activeQueue.length > 0 && activeQueue[0] === item) {
        activeQueue.shift();
      }
      activeQueue = null;
      pumpQueue();
    },
    function (err) {
      sending = false;
      item.retries = (item.retries || 0) + 1;
      if (item.retries <= 3) {
        setTimeout(pumpQueue, 150);
      } else {
        console.log("AppMessage drop after retries: " + JSON.stringify(err));
        if (activeQueue && activeQueue.length > 0 && activeQueue[0] === item) {
          activeQueue.shift();
        }
        activeQueue = null;
        pumpQueue();
      }
    }
  );
}

function purgeQueuedCmd(cmd) {
  function filterQueue(q) {
    var keep = [];
    for (var i = 0; i < q.length; i++) {
      if (i === 0 && sending && activeQueue === q) {
        keep.push(q[i]);
      } else if (q[i].msg.Cmd !== cmd) {
        keep.push(q[i]);
      }
    }
    return keep;
  }
  highQueue = filterQueue(highQueue);
  normalQueue = filterQueue(normalQueue);
}

function enqueue(msg, highPriority) {
  var obj = { msg: msg, retries: 0 };
  if (highPriority) {
    highQueue.push(obj);
  } else {
    normalQueue.push(obj);
  }
  pumpQueue();
}

function toE5(val) {
  return Math.round(val * 100000);
}

function inIrelandBounds(lat, lon) {
  return lat >= 51.35 && lat <= 55.45 && lon >= -10.70 && lon <= -5.35;
}

function readCachedLoc() {
  try {
    if (typeof localStorage !== "undefined" && localStorage) {
      var raw = localStorage.getItem(LAST_LOC_KEY);
      if (raw) return JSON.parse(raw);
    }
  } catch (e) {}
  return null;
}

function writeCachedLoc(lat, lon, area) {
  try {
    if (typeof localStorage !== "undefined" && localStorage) {
      localStorage.setItem(LAST_LOC_KEY, JSON.stringify({ lat: lat, lon: lon, area: area }));
    }
  } catch (e) {}
}

function resolveUserLocation(cb, onAreaResolved) {
  var settings = dests.getSettings();
  if (settings.locationMode === "custom" &&
      typeof settings.customLat === "number" &&
      typeof settings.customLon === "number" &&
      !isNaN(settings.customLat) && !isNaN(settings.customLon)) {
    currentAnchor.lat = settings.customLat;
    currentAnchor.lon = settings.customLon;
    currentAnchor.area = settings.customLabel || "Ireland";
    currentAnchor.gpsLive = true;
    cb(currentAnchor);
    return;
  }

  var cached = readCachedLoc();
  var done = false;
  var timer = setTimeout(function () {
    if (done) return;
    done = true;
    currentAnchor.gpsLive = false;
    cb(currentAnchor);
  }, 4000);

  if (typeof navigator !== "undefined" && navigator.geolocation) {
    navigator.geolocation.getCurrentPosition(
      function (pos) {
        if (done) return;
        done = true;
        clearTimeout(timer);
        var lat = pos.coords.latitude;
        var lon = pos.coords.longitude;
        if (inIrelandBounds(lat, lon)) {
          currentAnchor.lat = lat;
          currentAnchor.lon = lon;
          currentAnchor.gpsLive = true;
          var initialArea = "Ireland";
          if (cached && cached.area &&
              transit.haversineMeters(cached.lat, cached.lon, lat, lon) < 3000) {
            initialArea = cached.area;
          }
          currentAnchor.area = initialArea;
          cb(currentAnchor);

          transit.reverseAreaName(lat, lon, function (area) {
            if (area && inIrelandBounds(currentAnchor.lat, currentAnchor.lon) &&
                transit.haversineMeters(currentAnchor.lat, currentAnchor.lon, lat, lon) < 1000) {
              currentAnchor.area = area;
              writeCachedLoc(lat, lon, area);
              if (area !== initialArea && typeof onAreaResolved === "function") {
                onAreaResolved(currentAnchor);
              }
            }
          });
        } else {
          // Emulator / non-Ireland coordinates fall back cleanly to Dublin center
          currentAnchor.lat = 53.3498;
          currentAnchor.lon = -6.2603;
          currentAnchor.area = "Dublin";
          currentAnchor.gpsLive = false;
          cb(currentAnchor);
        }
      },
      function () {
        if (done) return;
        done = true;
        clearTimeout(timer);
        currentAnchor.lat = 53.3498;
        currentAnchor.lon = -6.2603;
        currentAnchor.area = "Dublin";
        currentAnchor.gpsLive = false;
        cb(currentAnchor);
      },
      { enableHighAccuracy: false, timeout: 3800, maximumAge: 120000 }
    );
  } else {
    clearTimeout(timer);
    done = true;
    cb(currentAnchor);
  }
}

function sendDestinations(lat, lon) {
  var list = dests.getDestinationsWithDistance(lat, lon);
  enqueue({ Cmd: RESP_DEST_BEGIN, Total: list.length }, false);
  for (var i = 0; i < list.length; i++) {
    var d = list[i];
    enqueue({
      Cmd: RESP_DEST_ITEM,
      Index: i,
      Total: list.length,
      Title: d.name,
      Subtitle: d.subtitle,
      MetaA: d.category,
      RadiusM: d.dist100m,
      LatE5: toE5(d.lat),
      LonE5: toE5(d.lon)
    }, false);
  }
}

function buildStopItemPayload(cmd, idx, total, it) {
  var packedMetaB = (it.mode & 0x0f) | (it.isLive ? 16 : 0) | (it.cancelled ? 32 : 0);
  return {
    Cmd: cmd,
    Index: idx,
    Total: total,
    Title: String(it.stopName || "Stop").slice(0, 29),
    Subtitle: String(it.headsign || "").slice(0, 27),
    Badge: String(it.route || "").slice(0, 9),
    Extra: (it.etaClock || "") + "|" + (it.stopCode || ""),
    RadiusM: it.distanceM || 0,
    MetaA: typeof it.etaMins === "number" ? it.etaMins : -999,
    MetaB: packedMetaB,
    MetaC: it.delayMin || 0,
    LatE5: toE5(it.lat),
    LonE5: toE5(it.lon)
  };
}

function sendNearbyStops(nearby) {
  cachedNearby = nearby || [];
  enqueue({ Cmd: RESP_NEARBY_BEGIN, Total: cachedNearby.length }, false);
  for (var i = 0; i < cachedNearby.length; i++) {
    enqueue(buildStopItemPayload(RESP_NEARBY_ITEM, i, cachedNearby.length, cachedNearby[i]), false);
  }
}

function sendSavedStops(items, highPriority) {
  var list = items || [];
  var hp = Boolean(highPriority);
  enqueue({ Cmd: RESP_SAVED_STOP_BEGIN, Total: list.length }, hp);
  for (var i = 0; i < list.length; i++) {
    enqueue(buildStopItemPayload(RESP_SAVED_STOP_ITEM, i, list.length, list[i]), hp);
  }
}

var _lastSavedRefreshAt = 0;

function refreshAndSendSavedStops(lat, lon, force, highPriority) {
  var saved = dests.loadSavedStops();
  if (saved.length === 0) {
    _lastSavedRefreshAt = 0;
    enqueue({ Cmd: RESP_SAVED_STOP_BEGIN, Total: 0 }, Boolean(highPriority));
    return;
  }
  var now = Date.now();
  if (!force && _lastSavedRefreshAt > 0 && (now - _lastSavedRefreshAt) < 12000) {
    return;
  }
  _lastSavedRefreshAt = now;
  transit.fetchSavedStopsLive(saved, lat, lon, function (err, items) {
    if (!err && items) {
      sendSavedStops(items, highPriority);
    }
  });
}

var _roadsReqGen = 0;
var _stopsReqGen = 0;

function sendBlobChunks(cmd, chunks, origLat, origLon, highPriority, extraRadiusM) {
  purgeQueuedCmd(cmd);
  for (var i = 0; i < chunks.length; i++) {
    var msg = {
      Cmd: cmd,
      Seq: i,
      Total: chunks.length,
      LatE5: toE5(origLat),
      LonE5: toE5(origLon),
      Blob: chunks[i]
    };
    if (extraRadiusM) {
      msg.RadiusM = extraRadiusM;
    }
    enqueue(msg, Boolean(highPriority));
  }
}

function mergeRecentStops(stops) {
  if (!stops || !stops.length) return;
  for (var i = 0; i < stops.length; i++) {
    var s = stops[i];
    if (!s || !s.stopId) continue;
    var found = -1;
    for (var j = 0; j < recentMapStops.length; j++) {
      if (recentMapStops[j].stopId === s.stopId) {
        found = j;
        break;
      }
    }
    if (found >= 0) {
      recentMapStops[found] = s;
    } else {
      recentMapStops.unshift(s);
    }
  }
  if (recentMapStops.length > 80) {
    recentMapStops.length = 80;
  }
}

function fetchAndPushMapRegion(lat, lon, radiusM, includeNearby) {
  var settings = dests.getSettings();
  var r = radiusM || 900;
  var roadsGen = ++_roadsReqGen;
  var stopsGen = ++_stopsReqGen;

  // Kick off vector tiles first so roads & parks render fast
  mapData.fetchMapRoads(lat, lon, Math.min(r, 3600), function (err, polys, meta) {
    if (roadsGen !== _roadsReqGen) return;
    if (!err && polys) {
      var roadChunks = mapData.packRoadsChunks(polys, lat, lon);
      var spanM = (meta && meta.spanM) ? meta.spanM : 710;
      sendBlobChunks(RESP_ROADS_BLOB, roadChunks, lat, lon, true, spanM);
    }
  });

  if (includeNearby) {
    transit.fetchNearbyStops(lat, lon, r, function (err, res) {
      if (stopsGen !== _stopsReqGen) return;
      if (!err && res) {
        sendNearbyStops(res.nearby);
        cachedMapStops = res.mapStops || [];
        mergeRecentStops(cachedMapStops);
        var stopChunks = mapData.packMapStopsBlob(cachedMapStops, lat, lon);
        sendBlobChunks(RESP_MAP_STOPS_BLOB, stopChunks, lat, lon, true);
      } else {
        enqueue({ Cmd: RESP_STATUS, Status: 1, Title: "TFI API unreachable" }, true);
      }
    }, function (earlyStops) {
      if (stopsGen !== _stopsReqGen) return;
      cachedMapStops = earlyStops || [];
      mergeRecentStops(cachedMapStops);
      var earlyChunks = mapData.packMapStopsBlob(cachedMapStops, lat, lon);
      sendBlobChunks(RESP_MAP_STOPS_BLOB, earlyChunks, lat, lon, true);
    });
  } else {
    transit.fetchMapStopsOnly(lat, lon, r, function (err, res) {
      if (stopsGen !== _stopsReqGen) return;
      if (!err && res && res.mapStops) {
        cachedMapStops = res.mapStops;
        mergeRecentStops(cachedMapStops);
        var stopChunks = mapData.packMapStopsBlob(cachedMapStops, lat, lon);
        sendBlobChunks(RESP_MAP_STOPS_BLOB, stopChunks, lat, lon, true);
      }
    });
  }

  transit.fetchLiveVehicles(lat, lon, Math.max(r, 1100), settings.ntaApiKey, function (err, vehs) {
    if (!err && vehs) {
      var vehChunks = mapData.packVehiclesBlob(vehs, lat, lon);
      sendBlobChunks(RESP_VEHICLES_BLOB, vehChunks, lat, lon, false);
    }
  });
}

var _lastSyncAt = 0;

function runFullSync(force, mapRadiusM) {
  var now = Date.now();
  if (!force && _lastSyncAt > 0 && (now - _lastSyncAt) < 2500) {
    return;
  }
  _lastSyncAt = now;
  var fetchR = (typeof mapRadiusM === "number" && mapRadiusM >= 500) ? mapRadiusM : 900;
  resolveUserLocation(function (loc) {
    enqueue({
      Cmd: RESP_LOCATION,
      LatE5: toE5(loc.lat),
      LonE5: toE5(loc.lon),
      Title: loc.area,
      MetaA: loc.gpsLive ? 1 : 0
    }, true);
    fetchAndPushMapRegion(loc.lat, loc.lon, fetchR, true);
    sendDestinations(loc.lat, loc.lon);
    refreshAndSendSavedStops(loc.lat, loc.lon, true, false);
  }, function (updatedLoc) {
    enqueue({
      Cmd: RESP_LOCATION,
      LatE5: toE5(updatedLoc.lat),
      LonE5: toE5(updatedLoc.lon),
      Title: updatedLoc.area,
      MetaA: updatedLoc.gpsLive ? 1 : 0
    }, true);
  });
}

function stopNameMatches(a, b) {
  var na = String(a || "").trim().toLowerCase();
  var nb = String(b || "").trim().toLowerCase();
  if (!na || !nb) return false;
  return na === nb || na.indexOf(nb) === 0 || nb.indexOf(na) === 0;
}

function handleGetStopDetail(payload) {
  var idx = typeof payload.Index === "number" ? payload.Index : -1;
  var hasCoords = Boolean(payload.LatE5 || payload.LonE5);
  var stopId = null;
  var stopLat = hasCoords ? (payload.LatE5 / 100000) : currentAnchor.lat;
  var stopLon = hasCoords ? (payload.LonE5 / 100000) : currentAnchor.lon;
  var stopName = payload.Title || "";

  if (idx >= 0 && idx < cachedNearby.length &&
      (!hasCoords || transit.haversineMeters(cachedNearby[idx].lat, cachedNearby[idx].lon, stopLat, stopLon) < 150)) {
    stopId = cachedNearby[idx].stopId;
    stopLat = cachedNearby[idx].lat;
    stopLon = cachedNearby[idx].lon;
    stopName = cachedNearby[idx].stopName;
  } else if (lastDetailStop &&
             transit.haversineMeters(lastDetailStop.lat, lastDetailStop.lon, stopLat, stopLon) < 20 &&
             (!stopName || stopNameMatches(lastDetailStop.stopName, stopName))) {
    stopId = lastDetailStop.stopId;
    stopLat = lastDetailStop.lat;
    stopLon = lastDetailStop.lon;
    stopName = lastDetailStop.stopName || stopName;
  } else {
    var lists = [dests.loadSavedStops(), cachedMapStops, recentMapStops, cachedNearby];
    var bestNameMatch = null;
    var bestNameDist = 45;
    var bestAnyMatch = null;
    var bestAnyDist = 120;

    for (var li = 0; li < lists.length; li++) {
      var arr = lists[li];
      for (var i = 0; i < arr.length; i++) {
        var cand = arr[i];
        if (!cand || !cand.stopId) continue;
        var cname = cand.name || cand.stopName || "";
        var d = transit.haversineMeters(cand.lat, cand.lon, stopLat, stopLon);
        if (stopName && d <= bestNameDist && stopNameMatches(cname, stopName)) {
          bestNameDist = d;
          bestNameMatch = cand;
        }
        if (d < bestAnyDist) {
          bestAnyDist = d;
          bestAnyMatch = cand;
        }
      }
    }
    var chosen = bestNameMatch || bestAnyMatch;
    if (chosen) {
      stopId = chosen.stopId;
      stopLat = chosen.lat;
      stopLon = chosen.lon;
      stopName = chosen.name || chosen.stopName || stopName;
    }
  }

  var settings = dests.getSettings();
  var pastMinutes = settings.pastMinutes;

  transit.fetchStopDetail(stopId, stopLat, stopLon, stopName, currentAnchor.lat, currentAnchor.lon, pastMinutes,
    function (err, detail) {
      if (err || !detail) {
        enqueue({ Cmd: RESP_STATUS, Status: 2, Title: "Departures unavailable" }, true);
        return;
      }
      if (detail.stopId) {
        lastDetailStop = {
          stopId: detail.stopId,
          stopName: detail.stopName || stopName,
          stopCode: detail.stopCode || "",
          mode: detail.mode,
          lat: detail.lat,
          lon: detail.lon
        };
      }
      var isSaved = dests.isStopSaved(detail.stopId, detail.stopName, detail.lat, detail.lon);
      enqueue({
        Cmd: RESP_DETAIL_HEADER,
        Title: String(detail.stopName).slice(0, 31),
        Subtitle: String(detail.subtitle).slice(0, 31),
        Total: detail.items.length,
        RadiusM: detail.distanceM || 0,
        MetaA: detail.mode,
        MetaB: detail.walkMin || 1,
        MetaC: isSaved ? 1 : 0,
        LatE5: toE5(detail.lat),
        LonE5: toE5(detail.lon)
      }, true);
      for (var i = 0; i < detail.items.length; i++) {
        var it = detail.items[i];
        var packedMetaB = (it.mode & 0x0f) | (it.isLive ? 16 : 0) | (it.cancelled ? 32 : 0);
        enqueue({
          Cmd: RESP_DETAIL_ITEM,
          Index: i,
          Total: detail.items.length,
          Badge: String(it.route).slice(0, 9),
          Title: String(it.headsign || "Terminus").slice(0, 27),
          Subtitle: String(it.origin || "").slice(0, 25),
          Extra: String(it.clockStr || "").slice(0, 7),
          MetaA: typeof it.etaMins === "number" ? it.etaMins : -999,
          MetaB: packedMetaB,
          MetaC: it.delayMin || 0
        }, true);
      }
    });
}

function handleGetDirections(payload) {
  var destIdx = typeof payload.Index === "number" ? payload.Index : 0;
  var itinIdx = typeof payload.MetaA === "number" ? payload.MetaA : 0;
  var list = dests.loadDestinations(currentAnchor.lat, currentAnchor.lon);
  var target = list[destIdx];
  var toLat = target ? target.lat : (payload.LatE5 / 100000);
  var toLon = target ? target.lon : (payload.LonE5 / 100000);
  var destName = target ? target.name : (payload.Title || "Destination");

  transit.fetchDirections(currentAnchor.lat, currentAnchor.lon, toLat, toLon, itinIdx,
    function (err, res) {
      if (err || !res) {
        enqueue({ Cmd: RESP_STATUS, Status: 3, Title: "No route found" }, true);
        return;
      }
      var dirStops = [];
      for (var si = 0; si < res.legs.length; si++) {
        var sl = res.legs[si];
        if (sl.mode !== 4 && sl.fromStopId) {
          dirStops.push({
            stopId: sl.fromStopId,
            stopName: sl.fromName,
            lat: sl.fromLat,
            lon: sl.fromLon,
            modes: [sl.mode === 1 ? "RAIL" : (sl.mode === 2 ? "TRAM" : "BUS")]
          });
        }
      }
      mergeRecentStops(dirStops);

      var sampledRoute = mapData.sampleRouteByLegs(res.legs, 80);

      enqueue({
        Cmd: RESP_DIR_HEADER,
        Title: String(destName).slice(0, 27),
        Subtitle: String(res.timeRange).slice(0, 19),
        Extra: (res.departTime || "") + "|" + (res.arriveTime || ""),
        RadiusM: res.totalMin,
        Index: res.itinIdx,
        Total: res.itinTotal,
        MetaA: res.transfers,
        MetaB: res.isLive ? 1 : 0
      }, true);
      for (var i = 0; i < res.legs.length; i++) {
        var leg = res.legs[i];
        var packedMetaB = (leg.mode & 0x0f) | (leg.isLive ? 16 : 0);
        var rng = (sampledRoute.ranges && sampledRoute.ranges[i])
          ? sampledRoute.ranges[i] : { start: 0, count: 0 };
        var stopLabel = (leg.mode === 4) ? (leg.toName || "") : (leg.fromName || "");
        enqueue({
          Cmd: RESP_DIR_LEG,
          Index: i,
          Total: res.legs.length,
          Badge: String(leg.badge).slice(0, 9),
          Title: String(leg.title).slice(0, 31),
          Subtitle: String(leg.subtitle).slice(0, 27),
          Extra: String(stopLabel).slice(0, 27),
          LatE5: toE5(leg.fromLat),
          LonE5: toE5(leg.fromLon),
          RadiusM: leg.distanceM,
          MetaA: leg.durationMin,
          MetaB: packedMetaB,
          MetaC: (rng.start & 0xff) | ((rng.count & 0xff) << 8)
        }, true);
      }
      var polyPts = (sampledRoute.pts && sampledRoute.pts.length > 0) ? sampledRoute.pts : res.routePts;
      if (polyPts && polyPts.length > 0) {
        var polyChunks = mapData.packRoutePolyBlob(polyPts, currentAnchor.lat, currentAnchor.lon);
        sendBlobChunks(RESP_ROUTE_POLY, polyChunks, currentAnchor.lat, currentAnchor.lon, true);
      }
    });
}

Pebble.addEventListener("ready", function () {
  console.log("TFI Transit PKJS ready");
  runFullSync();
});

Pebble.addEventListener("appmessage", function (e) {
  var p = e && e.payload ? e.payload : {};
  var cmd = p.Cmd;
  if (cmd === CMD_INIT_SYNC) {
    runFullSync(true, p.RadiusM || 900);
  } else if (cmd === CMD_FETCH_MAP_REGION) {
    var rLat = p.LatE5 ? (p.LatE5 / 100000) : currentAnchor.lat;
    var rLon = p.LonE5 ? (p.LonE5 / 100000) : currentAnchor.lon;
    fetchAndPushMapRegion(rLat, rLon, p.RadiusM || 900, false);
  } else if (cmd === CMD_REFRESH_VEHICLES) {
    var vLat = p.LatE5 ? (p.LatE5 / 100000) : currentAnchor.lat;
    var vLon = p.LonE5 ? (p.LonE5 / 100000) : currentAnchor.lon;
    var settings = dests.getSettings();
    transit.fetchLiveVehicles(vLat, vLon, Math.max(p.RadiusM || 1000, 1100), settings.ntaApiKey,
      function (err, vehs) {
        if (!err && vehs) {
          sendBlobChunks(RESP_VEHICLES_BLOB, mapData.packVehiclesBlob(vehs, vLat, vLon), vLat, vLon, false);
        }
      });
  } else if (cmd === CMD_GET_STOP_DETAIL) {
    handleGetStopDetail(p);
  } else if (cmd === CMD_GET_DIRECTIONS) {
    handleGetDirections(p);
  } else if (cmd === CMD_SAVE_DESTINATION) {
    var isCur = p.Index === 1;
    var sLat = isCur ? currentAnchor.lat : (p.LatE5 / 100000);
    var sLon = isCur ? currentAnchor.lon : (p.LonE5 / 100000);
    var sName = p.Title || currentAnchor.area || "Saved Spot";
    var sSub = p.Subtitle || currentAnchor.area || "Ireland";
    dests.addDestination(sName, sSub, sLat, sLon, 0);
    sendDestinations(currentAnchor.lat, currentAnchor.lon);
  } else if (cmd === CMD_SAVE_STOP) {
    var wantSave = (p.MetaA !== 0);
    var stLat = p.LatE5 ? (p.LatE5 / 100000) : currentAnchor.lat;
    var stLon = p.LonE5 ? (p.LonE5 / 100000) : currentAnchor.lon;
    var stName = p.Title || "Stop";
    var stMode = typeof p.MetaB === "number" ? p.MetaB : 0;
    var stId = "";
    var stCode = "";

    if (lastDetailStop &&
        transit.haversineMeters(lastDetailStop.lat, lastDetailStop.lon, stLat, stLon) < 50 &&
        (!stName || stopNameMatches(lastDetailStop.stopName, stName))) {
      stId = lastDetailStop.stopId || "";
      stName = lastDetailStop.stopName || stName;
      stCode = lastDetailStop.stopCode || "";
      stLat = lastDetailStop.lat;
      stLon = lastDetailStop.lon;
      if (typeof lastDetailStop.mode === "number") stMode = lastDetailStop.mode;
    } else {
      var sLists = [dests.loadSavedStops(), cachedMapStops, recentMapStops, cachedNearby];
      var bestNamed = null;
      var bestNamedDist = 60;
      var bestNear = null;
      var bestNearDist = 30;
      for (var li = 0; li < sLists.length; li++) {
        var arr = sLists[li];
        for (var i = 0; i < arr.length; i++) {
          var cand = arr[i];
          if (!cand) continue;
          var cname = cand.name || cand.stopName || "";
          var d = transit.haversineMeters(cand.lat, cand.lon, stLat, stLon);
          if (stName && d <= bestNamedDist && stopNameMatches(cname, stName)) {
            bestNamedDist = d;
            bestNamed = cand;
          }
          if (d <= bestNearDist) {
            bestNearDist = d;
            bestNear = cand;
          }
        }
      }
      var picked = bestNamed || bestNear;
      if (picked) {
        stId = picked.stopId || "";
        stName = picked.name || picked.stopName || stName;
        stCode = picked.stopCode || "";
        stLat = picked.lat;
        stLon = picked.lon;
        if (typeof picked.mode === "number") stMode = picked.mode;
      }
    }

    if (wantSave) {
      dests.addSavedStop({
        stopId: stId,
        stopName: stName,
        stopCode: stCode,
        mode: stMode,
        lat: stLat,
        lon: stLon
      });
    } else {
      dests.removeSavedStop(stId, stName, stLat, stLon);
    }
    refreshAndSendSavedStops(currentAnchor.lat, currentAnchor.lon, true, true);
  } else if (cmd === CMD_REFRESH_SAVED_STOPS) {
    refreshAndSendSavedStops(currentAnchor.lat, currentAnchor.lon, false, true);
  }
});

Pebble.addEventListener("showConfiguration", function () {
  var list = dests.loadDestinations(currentAnchor.lat, currentAnchor.lon);
  var settings = dests.getSettings();
  var savedStops = dests.loadSavedStops();
  Pebble.openURL(configPage.buildConfigUrl(list, settings, savedStops));
});

Pebble.addEventListener("webviewclosed", function (e) {
  if (!e || !e.response) return;
  try {
    var data = JSON.parse(decodeURIComponent(e.response));
    if (data.destinations) {
      dests.saveDestinations(data.destinations);
    }
    if (Array.isArray(data.savedStops)) {
      dests.saveSavedStops(data.savedStops);
    }
    if (data.settings) {
      dests.saveSettings(data.settings);
    }
    runFullSync(true);
  } catch (err) {
    console.log("Config parse error: " + err);
  }
});
