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

var currentAnchor = {
  lat: 53.3498,
  lon: -6.2603,
  area: "Dublin",
  gpsLive: false
};
var cachedNearby = [];
var cachedMapStops = [];
var lastDetailStop = null;

// Reliable FIFO AppMessage queue with retry
var sendQueue = [];
var sending = false;

function pumpQueue() {
  if (sending || sendQueue.length === 0) return;
  var item = sendQueue[0];
  sending = true;
  Pebble.sendAppMessage(
    item.msg,
    function () {
      sending = false;
      sendQueue.shift();
      pumpQueue();
    },
    function (err) {
      sending = false;
      item.retries = (item.retries || 0) + 1;
      if (item.retries <= 2) {
        setTimeout(pumpQueue, 120);
      } else {
        console.log("AppMessage drop after retries: " + JSON.stringify(err));
        sendQueue.shift();
        pumpQueue();
      }
    }
  );
}

function enqueue(msg) {
  sendQueue.push({ msg: msg, retries: 0 });
  pumpQueue();
}

function toE5(val) {
  return Math.round(val * 100000);
}

function inIrelandBounds(lat, lon) {
  return lat >= 51.35 && lat <= 55.45 && lon >= -10.70 && lon <= -5.35;
}

function resolveUserLocation(cb) {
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

  var done = false;
  var timer = setTimeout(function () {
    if (done) return;
    done = true;
    currentAnchor.gpsLive = false;
    cb(currentAnchor);
  }, 5500);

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
          transit.reverseAreaName(lat, lon, function (area) {
            currentAnchor.area = area;
            cb(currentAnchor);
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
      { enableHighAccuracy: false, timeout: 5000, maximumAge: 60000 }
    );
  } else {
    clearTimeout(timer);
    done = true;
    cb(currentAnchor);
  }
}

function sendDestinations(lat, lon) {
  var list = dests.getDestinationsWithDistance(lat, lon);
  enqueue({ Cmd: RESP_DEST_BEGIN, Total: list.length });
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
    });
  }
}

function sendNearbyStops(nearby) {
  cachedNearby = nearby || [];
  enqueue({ Cmd: RESP_NEARBY_BEGIN, Total: cachedNearby.length });
  for (var i = 0; i < cachedNearby.length; i++) {
    var it = cachedNearby[i];
    var packedMetaB = (it.mode & 0x0f) | (it.isLive ? 16 : 0) | (it.cancelled ? 32 : 0);
    enqueue({
      Cmd: RESP_NEARBY_ITEM,
      Index: i,
      Total: cachedNearby.length,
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
    });
  }
}

function sendBlobChunks(cmd, chunks, origLat, origLon) {
  for (var i = 0; i < chunks.length; i++) {
    enqueue({
      Cmd: cmd,
      Seq: i,
      Total: chunks.length,
      LatE5: toE5(origLat),
      LonE5: toE5(origLon),
      Blob: chunks[i]
    });
  }
}

function fetchAndPushMapRegion(lat, lon, radiusM, includeNearby) {
  var settings = dests.getSettings();
  var r = radiusM || 900;

  transit.fetchNearbyStops(lat, lon, r, function (err, res) {
    if (!err && res) {
      if (includeNearby) {
        sendNearbyStops(res.nearby);
      }
      cachedMapStops = res.mapStops || [];
      var stopChunks = mapData.packMapStopsBlob(cachedMapStops, lat, lon);
      sendBlobChunks(RESP_MAP_STOPS_BLOB, stopChunks, lat, lon);
    } else if (includeNearby) {
      enqueue({ Cmd: RESP_STATUS, Status: 1, Title: "TFI API unreachable" });
    }
  });

  transit.fetchLiveVehicles(lat, lon, Math.max(r, 1100), settings.ntaApiKey, function (err, vehs) {
    if (!err && vehs) {
      var vehChunks = mapData.packVehiclesBlob(vehs, lat, lon);
      sendBlobChunks(RESP_VEHICLES_BLOB, vehChunks, lat, lon);
    }
  });

  mapData.fetchMapRoads(lat, lon, Math.min(r, 1500), function (err, polys) {
    if (!err && polys) {
      var roadChunks = mapData.packRoadsChunks(polys, lat, lon);
      sendBlobChunks(RESP_ROADS_BLOB, roadChunks, lat, lon);
    }
  });
}

var _lastSyncAt = 0;

function runFullSync(force) {
  var now = Date.now();
  if (!force && _lastSyncAt > 0 && (now - _lastSyncAt) < 2500) {
    return;
  }
  _lastSyncAt = now;
  resolveUserLocation(function (loc) {
    enqueue({
      Cmd: RESP_LOCATION,
      LatE5: toE5(loc.lat),
      LonE5: toE5(loc.lon),
      Title: loc.area,
      MetaA: loc.gpsLive ? 1 : 0
    });
    sendDestinations(loc.lat, loc.lon);
    fetchAndPushMapRegion(loc.lat, loc.lon, 900, true);
  });
}

function handleGetStopDetail(payload) {
  var idx = typeof payload.Index === "number" ? payload.Index : -1;
  var stopId = null;
  var stopLat = payload.LatE5 ? (payload.LatE5 / 100000) : currentAnchor.lat;
  var stopLon = payload.LonE5 ? (payload.LonE5 / 100000) : currentAnchor.lon;
  var stopName = payload.Title || "";

  if (idx >= 0 && idx < cachedNearby.length) {
    stopId = cachedNearby[idx].stopId;
    stopLat = cachedNearby[idx].lat;
    stopLon = cachedNearby[idx].lon;
    stopName = cachedNearby[idx].stopName;
  } else if (lastDetailStop &&
             transit.haversineMeters(lastDetailStop.lat, lastDetailStop.lon, stopLat, stopLon) < 35) {
    stopId = lastDetailStop.stopId;
    stopLat = lastDetailStop.lat;
    stopLon = lastDetailStop.lon;
    stopName = lastDetailStop.stopName || stopName;
  } else {
    var bestDist = 120;
    var bestMatch = null;
    for (var i = 0; i < cachedMapStops.length; i++) {
      var dMap = transit.haversineMeters(cachedMapStops[i].lat, cachedMapStops[i].lon, stopLat, stopLon);
      if (dMap < bestDist) {
        bestDist = dMap;
        bestMatch = cachedMapStops[i];
      }
    }
    for (var j = 0; j < cachedNearby.length; j++) {
      var dNb = transit.haversineMeters(cachedNearby[j].lat, cachedNearby[j].lon, stopLat, stopLon);
      if (dNb < bestDist) {
        bestDist = dNb;
        bestMatch = cachedNearby[j];
      }
    }
    if (bestMatch) {
      stopId = bestMatch.stopId;
      stopLat = bestMatch.lat;
      stopLon = bestMatch.lon;
      stopName = bestMatch.name || bestMatch.stopName || stopName;
    }
  }

  var settings = dests.getSettings();
  var pastMinutes = settings.pastMinutes;

  transit.fetchStopDetail(stopId, stopLat, stopLon, stopName, currentAnchor.lat, currentAnchor.lon, pastMinutes,
    function (err, detail) {
      if (err || !detail) {
        enqueue({ Cmd: RESP_STATUS, Status: 2, Title: "Departures unavailable" });
        return;
      }
      if (detail.stopId) {
        lastDetailStop = {
          stopId: detail.stopId,
          stopName: detail.stopName || stopName,
          lat: detail.lat,
          lon: detail.lon
        };
      }
      enqueue({
        Cmd: RESP_DETAIL_HEADER,
        Title: String(detail.stopName).slice(0, 31),
        Subtitle: String(detail.subtitle).slice(0, 31),
        Total: detail.items.length,
        RadiusM: detail.distanceM || 0,
        MetaA: detail.mode,
        MetaB: detail.walkMin || 1,
        LatE5: toE5(detail.lat),
        LonE5: toE5(detail.lon)
      });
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
        });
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
        enqueue({ Cmd: RESP_STATUS, Status: 3, Title: "No route found" });
        return;
      }
      enqueue({
        Cmd: RESP_DIR_HEADER,
        Title: String(destName).slice(0, 27),
        Subtitle: String(res.timeRange).slice(0, 19),
        RadiusM: res.totalMin,
        Index: res.itinIdx,
        Total: res.itinTotal,
        MetaA: res.transfers,
        MetaB: res.isLive ? 1 : 0
      });
      for (var i = 0; i < res.legs.length; i++) {
        var leg = res.legs[i];
        var packedMetaB = (leg.mode & 0x0f) | (leg.isLive ? 16 : 0);
        enqueue({
          Cmd: RESP_DIR_LEG,
          Index: i,
          Total: res.legs.length,
          Badge: String(leg.badge).slice(0, 9),
          Title: String(leg.title).slice(0, 31),
          Subtitle: String(leg.subtitle).slice(0, 27),
          Extra: String(leg.headsign || "").slice(0, 23),
          RadiusM: leg.distanceM,
          MetaA: leg.durationMin,
          MetaB: packedMetaB
        });
      }
      if (res.routePts && res.routePts.length > 0) {
        var polyChunks = mapData.packRoutePolyBlob(res.routePts, currentAnchor.lat, currentAnchor.lon);
        sendBlobChunks(RESP_ROUTE_POLY, polyChunks, currentAnchor.lat, currentAnchor.lon);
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
    runFullSync(true);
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
          sendBlobChunks(RESP_VEHICLES_BLOB, mapData.packVehiclesBlob(vehs, vLat, vLon), vLat, vLon);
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
  }
});

Pebble.addEventListener("showConfiguration", function () {
  var list = dests.loadDestinations(currentAnchor.lat, currentAnchor.lon);
  var settings = dests.getSettings();
  Pebble.openURL(configPage.buildConfigUrl(list, settings));
});

Pebble.addEventListener("webviewclosed", function (e) {
  if (!e || !e.response) return;
  try {
    var data = JSON.parse(decodeURIComponent(e.response));
    if (data.destinations) {
      dests.saveDestinations(data.destinations);
    }
    if (data.settings) {
      dests.saveSettings(data.settings);
    }
    runFullSync();
  } catch (err) {
    console.log("Config parse error: " + err);
  }
});
