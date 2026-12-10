"use strict";

var mapData = require("./map_data");

var UA = "pebble-tfi-transit/1.0 (https://github.com/SirLoveWalter/pebble-tfi-transit)";
var ETA_UNKNOWN = -999;

// Pure-JS Europe/Dublin DST helper (last Sunday in March 01:00Z -> last Sunday in Oct 01:00Z)
function lastSundayUtcDay(year, monthZeroIndexed) {
  var d = new Date(Date.UTC(year, monthZeroIndexed + 1, 0));
  return d.getUTCDate() - d.getUTCDay();
}

function isIrelandDstUtcMs(utcMs) {
  var d = new Date(utcMs);
  var yr = d.getUTCFullYear();
  var marchDay = lastSundayUtcDay(yr, 2);
  var octDay = lastSundayUtcDay(yr, 9);
  var startDst = Date.UTC(yr, 2, marchDay, 1, 0, 0);
  var endDst = Date.UTC(yr, 9, octDay, 1, 0, 0);
  return utcMs >= startDst && utcMs < endDst;
}

function formatDublinClock(isoStr) {
  if (!isoStr) return "";
  var ms = Date.parse(isoStr);
  if (isNaN(ms)) return "";
  var offsetMs = isIrelandDstUtcMs(ms) ? 3600000 : 0;
  var loc = new Date(ms + offsetMs);
  var hh = loc.getUTCHours();
  var mm = loc.getUTCMinutes();
  return (hh < 10 ? "0" : "") + hh + ":" + (mm < 10 ? "0" : "") + mm;
}

function haversineMeters(lat1, lon1, lat2, lon2) {
  var R = 6371000;
  var rad = Math.PI / 180;
  var dLat = (lat2 - lat1) * rad;
  var dLon = (lon2 - lon1) * rad;
  var a = Math.sin(dLat / 2) * Math.sin(dLat / 2) +
          Math.cos(lat1 * rad) * Math.cos(lat2 * rad) *
          Math.sin(dLon / 2) * Math.sin(dLon / 2);
  return Math.round(R * 2 * Math.atan2(Math.sqrt(a), Math.sqrt(1 - a)));
}

function normalizeMode(modeStr, routeShortName) {
  var m = String(modeStr || "").toUpperCase();
  var r = String(routeShortName || "").toUpperCase();
  if (m === "TRAM" || r === "RED" || r === "GREEN" || r === "LUAS") return 2; // MODE_TRAM
  if (m === "RAIL" || m === "REGIONAL_RAIL" || m === "SUBURBAN" ||
      m === "HIGHSPEED_RAIL" || m === "LONG_DISTANCE" || m === "SUBWAY" ||
      r.indexOf("DART") >= 0 || r === "RAIL") {
    return 1; // MODE_RAIL
  }
  if (m === "COACH") return 3; // MODE_COACH
  if (m === "WALK") return 4;  // MODE_WALK
  return 0;                    // MODE_BUS
}

function httpGet(url, headers, timeoutMs, cb) {
  var xhr = new XMLHttpRequest();
  xhr.open("GET", url, true);
  if (headers) {
    for (var k in headers) {
      if (Object.prototype.hasOwnProperty.call(headers, k)) {
        try { xhr.setRequestHeader(k, headers[k]); } catch (e) {}
      }
    }
  }
  try { xhr.setRequestHeader("User-Agent", UA); } catch (e) {}
  xhr.timeout = timeoutMs || 8000;
  xhr.onreadystatechange = function () {
    if (xhr.readyState !== 4) return;
    if (xhr.status >= 200 && xhr.status < 300) {
      cb(null, xhr.responseText);
    } else {
      cb(new Error("HTTP " + xhr.status + " for " + url));
    }
  };
  xhr.ontimeout = function () { cb(new Error("Timeout for " + url)); };
  xhr.onerror = function () { cb(new Error("Network error for " + url)); };
  xhr.send(null);
}

function httpGetJson(url, headers, timeoutMs, cb) {
  httpGet(url, headers, timeoutMs, function (err, text) {
    if (err) {
      cb(err);
      return;
    }
    try {
      cb(null, JSON.parse(text));
    } catch (e) {
      cb(e);
    }
  });
}

function computeStopTimeEntry(st, allowNegative) {
  var place = st.place || {};
  var depIso = place.departure || place.arrival || place.scheduledDeparture || place.scheduledArrival || "";
  var schedIso = place.scheduledDeparture || place.scheduledArrival || depIso;
  var depMs = Date.parse(depIso);
  var schedMs = Date.parse(schedIso);
  var nowMs = Date.now();
  var rawMins = isNaN(depMs) ? ETA_UNKNOWN : (Math.round((depMs - nowMs) / 60000) || 0);
  var etaMins = isNaN(depMs) ? ETA_UNKNOWN : (allowNegative ? rawMins : Math.max(0, rawMins));
  var delayMin = (!isNaN(depMs) && !isNaN(schedMs)) ? (Math.round((depMs - schedMs) / 60000) || 0) : 0;

  var route = st.routeShortName || st.displayName || "";
  if (!route && st.mode) {
    route = (st.mode === "TRAM") ? "LUAS" : (st.mode.indexOf("RAIL") >= 0 ? "RAIL" : "BUS");
  }
  var headsign = st.headsign || (st.tripTo && st.tripTo.name) || "";
  var origin = (st.tripFrom && st.tripFrom.name) || "";
  var cancelled = Boolean(st.cancelled || st.tripCancelled || place.cancelled);

  return {
    route: route,
    headsign: headsign,
    origin: origin,
    clockStr: formatDublinClock(depIso),
    etaMins: etaMins,
    delayMin: delayMin,
    mode: normalizeMode(st.mode, route),
    isLive: Boolean(st.realTime),
    cancelled: cancelled,
    stopCode: place.stopCode || "",
    depMs: depMs
  };
}

function runConcurrent(items, limit, worker, done) {
  var results = new Array(items.length);
  if (items.length === 0) {
    done(results);
    return;
  }
  var nextIdx = 0;
  var active = 0;
  var completed = 0;

  function pump() {
    while (active < limit && nextIdx < items.length) {
      (function (idx) {
        active++;
        worker(items[idx], idx, function (res) {
          results[idx] = res;
          active--;
          completed++;
          if (completed === items.length) {
            done(results);
          } else {
            pump();
          }
        });
      })(nextIdx++);
    }
  }
  pump();
}

function queryTransitousMapStops(lat, lon, radiusM, cb) {
  var dlat = radiusM / 111200;
  var dlon = radiusM / 66500;
  var minLat = (lat - dlat).toFixed(5);
  var minLon = (lon - dlon).toFixed(5);
  var maxLat = (lat + dlat).toFixed(5);
  var maxLon = (lon + dlon).toFixed(5);
  var url = "https://api.transitous.org/api/v1/map/stops?min=" +
            minLat + "," + minLon + "&max=" + maxLat + "," + maxLon;
  httpGetJson(url, null, 8500, function (err, res) {
    if (err) {
      httpGetJson(url, null, 8500, cb);
    } else {
      cb(null, res);
    }
  });
}

function fetchStopSummary(stop, distM, cb) {
  function queryWithId(resolvedId, resolvedName, resolvedLat, resolvedLon, fallbackModes) {
    var nowIso = new Date().toISOString();
    var stUrl = "https://api.transitous.org/api/v5/stoptimes?stopId=" +
                encodeURIComponent(resolvedId) + "&n=6&time=" +
                encodeURIComponent(nowIso);
    httpGetJson(stUrl, null, 6500, function (stErr, stData) {
      var list = (!stErr && stData && stData.stopTimes) ? stData.stopTimes : [];
      var nowMs = Date.now();
      var chosen = null;
      for (var j = 0; j < list.length; j++) {
        var entry = computeStopTimeEntry(list[j], false);
        if (!isNaN(entry.depMs) && entry.depMs < nowMs - 45000) continue;
        chosen = entry;
        break;
      }
      var fallbackMode = (fallbackModes && fallbackModes.length > 0)
                           ? normalizeMode(fallbackModes[0], chosen ? chosen.route : "")
                           : (typeof stop.mode === "number" ? stop.mode : 0);
      var stopCode = (stData && stData.place && stData.place.stopCode) ||
                     (chosen && chosen.stopCode) || stop.stopCode || "";
      cb({
        stopId: resolvedId,
        stopName: (stData && stData.place && stData.place.name) || resolvedName || "Stop",
        headsign: chosen ? chosen.headsign : "",
        route: chosen ? chosen.route : "",
        etaClock: chosen ? chosen.clockStr : "",
        stopCode: stopCode,
        distanceM: distM,
        etaMins: chosen ? chosen.etaMins : ETA_UNKNOWN,
        delayMin: chosen ? chosen.delayMin : 0,
        mode: chosen ? chosen.mode : fallbackMode,
        isLive: chosen ? chosen.isLive : false,
        cancelled: chosen ? chosen.cancelled : false,
        lat: (stData && stData.place && typeof stData.place.lat === "number") ? stData.place.lat : resolvedLat,
        lon: (stData && stData.place && typeof stData.place.lon === "number") ? stData.place.lon : resolvedLon
      });
    });
  }

  var baseName = stop.stopName || stop.name || "Stop";
  if (stop.stopId) {
    queryWithId(stop.stopId, baseName, stop.lat, stop.lon, stop.modes);
    return;
  }

  queryTransitousMapStops(stop.lat, stop.lon, 250, function (err, rawStops) {
    if (!err && Array.isArray(rawStops)) {
      var valid = rawStops.filter(function (s) {
        return s && s.stopId && s.modes && s.modes.length > 0 &&
               typeof s.lat === "number" && typeof s.lon === "number";
      });
      if (valid.length > 0) {
        var targetName = String(baseName).trim().toLowerCase();
        for (var vi = 0; vi < valid.length; vi++) {
          valid[vi]._d = haversineMeters(stop.lat, stop.lon, valid[vi].lat, valid[vi].lon);
        }
        valid.sort(function (a, b) {
          if (targetName) {
            var na = String(a.name || "").trim().toLowerCase();
            var nb = String(b.name || "").trim().toLowerCase();
            var ma = (a._d <= 60 && (na === targetName || na.indexOf(targetName) === 0 || targetName.indexOf(na) === 0)) ? 0 : 1;
            var mb = (b._d <= 60 && (nb === targetName || nb.indexOf(targetName) === 0 || targetName.indexOf(nb) === 0)) ? 0 : 1;
            if (ma !== mb) return ma - mb;
          }
          return a._d - b._d;
        });
        var best = valid[0];
        queryWithId(best.stopId, best.name || baseName, best.lat, best.lon, best.modes);
        return;
      }
    }
    cb({
      stopId: "",
      stopName: baseName,
      headsign: "",
      route: "",
      etaClock: "",
      stopCode: stop.stopCode || "",
      distanceM: distM,
      etaMins: ETA_UNKNOWN,
      delayMin: 0,
      mode: typeof stop.mode === "number" ? stop.mode : 0,
      isLive: false,
      cancelled: false,
      lat: stop.lat,
      lon: stop.lon
    });
  });
}

function fetchNearbyStops(lat, lon, radiusM, cb, onStopsReady) {
  var initialR = radiusM || 900;
  queryTransitousMapStops(lat, lon, initialR, function (err, rawStops) {
    if (err) {
      cb(err);
      return;
    }
    var valid = (rawStops || []).filter(function (s) {
      return s && s.stopId && s.modes && s.modes.length > 0 &&
             typeof s.lat === "number" && typeof s.lon === "number";
    });

    function processStops(stopList) {
      for (var i = 0; i < stopList.length; i++) {
        stopList[i]._distM = haversineMeters(lat, lon, stopList[i].lat, stopList[i].lon);
      }
      stopList.sort(function (a, b) { return a._distM - b._distM; });

      if (typeof onStopsReady === "function") {
        var earlyStops = [];
        var maxEarly = Math.min(stopList.length, 40);
        for (var em = 0; em < maxEarly; em++) {
          var es = stopList[em];
          earlyStops.push({
            stopId: es.stopId,
            name: es.name || "Stop",
            lat: es.lat,
            lon: es.lon,
            mode: normalizeMode(es.modes[0], ""),
            etaMins: 255,
            nearbyIdx: (em < 12) ? em : -1
          });
        }
        onStopsReady(earlyStops);
      }

      var topNearby = stopList.slice(0, 12);
      runConcurrent(topNearby, 4, function (stop, idx, next) {
        fetchStopSummary(stop, stop._distM, next);
      }, function (nearbyItems) {
        var nearbyById = {};
        for (var k = 0; k < nearbyItems.length; k++) {
          nearbyById[nearbyItems[k].stopId] = { idx: k, item: nearbyItems[k] };
        }
        var mapStops = [];
        var maxMap = Math.min(stopList.length, 40);
        for (var m = 0; m < maxMap; m++) {
          var s = stopList[m];
          var nb = nearbyById[s.stopId];
          mapStops.push({
            stopId: s.stopId,
            name: s.name || "Stop",
            lat: s.lat,
            lon: s.lon,
            mode: nb ? nb.item.mode : normalizeMode(s.modes[0], ""),
            etaMins: nb ? nb.item.etaMins : 255,
            nearbyIdx: nb ? nb.idx : -1
          });
        }
        cb(null, { nearby: nearbyItems, mapStops: mapStops });
      });
    }

    if (valid.length < 4 && initialR < 3500) {
      queryTransitousMapStops(lat, lon, 3800, function (err2, wider) {
        var combined = (!err2 && wider && wider.length > valid.length)
          ? wider.filter(function (s) {
              return s && s.stopId && s.modes && s.modes.length > 0 &&
                     typeof s.lat === "number" && typeof s.lon === "number";
            })
          : valid;
        processStops(combined);
      });
    } else {
      processStops(valid);
    }
  });
}

function fetchSavedStopsLive(savedList, userLat, userLon, cb) {
  var list = (savedList || []).slice(0, 8);
  if (list.length === 0) {
    cb(null, []);
    return;
  }
  var sorted = [];
  for (var i = 0; i < list.length; i++) {
    var s = list[i];
    if (!s || typeof s.lat !== "number" || typeof s.lon !== "number") continue;
    var distM = haversineMeters(userLat, userLon, s.lat, s.lon);
    sorted.push({
      stopId: s.stopId || "",
      stopName: s.stopName || s.name || "Stop",
      stopCode: s.stopCode || "",
      mode: typeof s.mode === "number" ? s.mode : 0,
      lat: s.lat,
      lon: s.lon,
      _distM: distM
    });
  }
  sorted.sort(function (a, b) { return a._distM - b._distM; });
  runConcurrent(sorted, 4, function (stop, idx, next) {
    fetchStopSummary(stop, stop._distM, next);
  }, function (items) {
    cb(null, items);
  });
}

function fetchMapStopsOnly(lat, lon, radiusM, cb) {
  var r = radiusM || 900;
  queryTransitousMapStops(lat, lon, r, function (err, rawStops) {
    if (err) {
      cb(err);
      return;
    }
    var valid = (rawStops || []).filter(function (s) {
      return s && s.stopId && s.modes && s.modes.length > 0 &&
             typeof s.lat === "number" && typeof s.lon === "number";
    });
    for (var i = 0; i < valid.length; i++) {
      valid[i]._distM = haversineMeters(lat, lon, valid[i].lat, valid[i].lon);
    }
    valid.sort(function (a, b) { return a._distM - b._distM; });

    var mapStops = [];
    var maxMap = Math.min(valid.length, 40);
    for (var m = 0; m < maxMap; m++) {
      var s = valid[m];
      mapStops.push({
        stopId: s.stopId,
        name: s.name || "Stop",
        lat: s.lat,
        lon: s.lon,
        mode: normalizeMode(s.modes[0], ""),
        etaMins: 255,
        nearbyIdx: -1
      });
    }
    cb(null, { mapStops: mapStops });
  });
}

function fetchStopDetail(stopId, stopLat, stopLon, stopName, userLat, userLon, pastMinutes, cb) {
  if (typeof pastMinutes === "function") {
    cb = pastMinutes;
    pastMinutes = 5;
  }
  var pastMin = (typeof pastMinutes === "number" && !isNaN(pastMinutes)) ? Math.round(pastMinutes) : 5;
  if (pastMin < 0) pastMin = 0;
  if (pastMin > 60) pastMin = 60;

  function finalizeStopTimes(rawList, place, resolvedId, resolvedName, resolvedLat, resolvedLon, fallbackMode) {
    var nowMs = Date.now();
    var windowMs = pastMin > 0 ? (pastMin * 60000 + 30000) : 45000;
    var startMs = nowMs - windowMs;
    var seen = {};
    var items = [];

    for (var i = 0; i < rawList.length; i++) {
      var entry = computeStopTimeEntry(rawList[i], true);
      if (!isNaN(entry.depMs)) {
        if (entry.depMs < startMs) continue;
        if (pastMin === 0 && entry.etaMins < 0 && entry.etaMins > ETA_UNKNOWN) continue;
        if (pastMin > 0 && entry.etaMins < -pastMin && entry.etaMins > ETA_UNKNOWN) continue;
      }
      var key = (isNaN(entry.depMs) ? "x" : String(entry.depMs)) + "|" + entry.route + "|" + entry.headsign;
      if (seen[key]) continue;
      seen[key] = true;
      items.push(entry);
    }

    items.sort(function (a, b) {
      var ta = isNaN(a.depMs) ? Infinity : a.depMs;
      var tb = isNaN(b.depMs) ? Infinity : b.depMs;
      return ta - tb;
    });

    if (items.length > 24) {
      var past = [];
      var future = [];
      for (var k = 0; k < items.length; k++) {
        if (items[k].etaMins < 0 && items[k].etaMins > ETA_UNKNOWN) {
          past.push(items[k]);
        } else {
          future.push(items[k]);
        }
      }
      var keepFuture = future.slice(0, Math.min(future.length, 10));
      var maxPast = 24 - keepFuture.length;
      var keepPast = past.slice(Math.max(0, past.length - maxPast));
      items = keepPast.concat(keepFuture);
    }

    var latVal = place.lat || resolvedLat;
    var lonVal = place.lon || resolvedLon;
    var distM = haversineMeters(userLat, userLon, latVal, lonVal);
    var walkMin = Math.max(1, Math.round(distM / 78));
    var stopCode = place.stopCode || "";
    var subParts = [];
    if (stopCode) subParts.push("Stop " + stopCode);
    subParts.push(distM < 1000 ? (distM + "m") : ((distM / 1000).toFixed(1) + "km"));
    subParts.push(walkMin + "m walk");

    cb(null, {
      stopId: resolvedId,
      stopName: place.name || resolvedName || "Stop",
      stopCode: stopCode,
      subtitle: subParts.join(" · "),
      walkMin: walkMin,
      distanceM: distM,
      mode: items.length > 0 ? items[0].mode : fallbackMode,
      lat: latVal,
      lon: lonVal,
      items: items
    });
  }

  function loadStopTimes(resolvedId, resolvedName, resolvedLat, resolvedLon, fallbackMode) {
    var nowMs = Date.now();
    var startMs = nowMs - (pastMin > 0 ? pastMin * 60000 : 30000);
    var startIso = new Date(startMs).toISOString();
    var queryN = Math.min(40, Math.max(20, 14 + pastMin * 3));
    var url = "https://api.transitous.org/api/v5/stoptimes?stopId=" +
              encodeURIComponent(resolvedId) + "&time=" + encodeURIComponent(startIso) +
              "&n=" + queryN;
    httpGetJson(url, null, 7500, function (err, data) {
      if (err || !data) {
        cb(err || new Error("No stop times"));
        return;
      }
      var place = data.place || {};
      var raw = data.stopTimes || [];
      var hasUpcoming = false;
      for (var i = 0; i < raw.length; i++) {
        var e = computeStopTimeEntry(raw[i], true);
        if (e.etaMins >= 0) {
          hasUpcoming = true;
          break;
        }
      }
      if (pastMin > 0 && raw.length >= queryN && !hasUpcoming) {
        var nowUrl = "https://api.transitous.org/api/v5/stoptimes?stopId=" +
                     encodeURIComponent(resolvedId) + "&time=" + encodeURIComponent(new Date().toISOString()) +
                     "&n=14";
        httpGetJson(nowUrl, null, 6500, function (err2, data2) {
          var combined = (!err2 && data2 && data2.stopTimes) ? raw.concat(data2.stopTimes) : raw;
          finalizeStopTimes(combined, place, resolvedId, resolvedName, resolvedLat, resolvedLon, fallbackMode);
        });
        return;
      }
      finalizeStopTimes(raw, place, resolvedId, resolvedName, resolvedLat, resolvedLon, fallbackMode);
    });
  }

  if (stopId) {
    loadStopTimes(stopId, stopName, stopLat, stopLon, 0);
    return;
  }

  queryTransitousMapStops(stopLat, stopLon, 350, function (err, stops) {
    if (err || !stops || stops.length === 0) {
      cb(err || new Error("Stop not found"));
      return;
    }
    var valid = stops.filter(function (s) { return s && s.stopId && s.modes && s.modes.length > 0; });
    for (var vi = 0; vi < valid.length; vi++) {
      valid[vi]._d = haversineMeters(stopLat, stopLon, valid[vi].lat, valid[vi].lon);
    }
    var targetName = String(stopName || "").trim().toLowerCase();
    valid.sort(function (a, b) {
      if (targetName) {
        var na = String(a.name || "").trim().toLowerCase();
        var nb = String(b.name || "").trim().toLowerCase();
        var ma = (a._d <= 60 && (na === targetName || na.indexOf(targetName) === 0 || targetName.indexOf(na) === 0)) ? 0 : 1;
        var mb = (b._d <= 60 && (nb === targetName || nb.indexOf(targetName) === 0 || targetName.indexOf(nb) === 0)) ? 0 : 1;
        if (ma !== mb) return ma - mb;
      }
      return a._d - b._d;
    });
    if (valid.length === 0) {
      cb(new Error("No active stop near pin"));
      return;
    }
    var best = valid[0];
    loadStopTimes(best.stopId, best.name || stopName, best.lat, best.lon,
                  normalizeMode(best.modes[0], ""));
  });
}

function parseIrishRailXml(xml) {
  var trains = [];
  if (!xml) return trains;
  var blockRe = /<objTrainPositions>([\s\S]*?)<\/objTrainPositions>/g;
  var m;
  function tag(block, name) {
    var r = new RegExp("<" + name + ">([\\s\\S]*?)<\\/" + name + ">");
    var res = r.exec(block);
    return res ? res[1].trim() : "";
  }
  while ((m = blockRe.exec(xml)) !== null) {
    var blk = m[1];
    var lat = parseFloat(tag(blk, "TrainLatitude"));
    var lon = parseFloat(tag(blk, "TrainLongitude"));
    if (isNaN(lat) || isNaN(lon) || (lat === 0 && lon === 0)) continue;
    var code = tag(blk, "TrainCode");
    var dir = tag(blk, "Direction");
    var msg = tag(blk, "PublicMessage").replace(/\\n/g, " ");
    var dest = dir.replace(/^To\s+/i, "");
    if (!dest && msg) dest = msg.slice(0, 15);
    var route = (code && code.charAt(0) === "E") ? "DART" : (code || "RAIL");
    trains.push({
      lat: lat,
      lon: lon,
      mode: 1, // MODE_RAIL
      heading: 0,
      delayMin: 0,
      isLive: true,
      route: route,
      dest: dest || "Irish Rail"
    });
  }
  return trains;
}

function fetchLiveVehicles(lat, lon, radiusM, ntaApiKey, cb) {
  var r = Math.max(800, Math.min(4500, radiusM || 1100));
  var dlat = r / 111200;
  var dlon = r / 66500;
  var bustimesUrl = "https://bustimes.org/vehicles.json?ymin=" + (lat - dlat).toFixed(5) +
                    "&xmin=" + (lon - dlon).toFixed(5) +
                    "&ymax=" + (lat + dlat).toFixed(5) +
                    "&xmax=" + (lon + dlon).toFixed(5);
  var railUrl = "http://api.irishrail.ie/realtime/realtime.asmx/getCurrentTrainsXML";

  var pending = ntaApiKey ? 3 : 2;
  var buses = [];
  var trains = [];
  var ntaVehicles = [];

  function finish() {
    pending--;
    if (pending > 0) return;

    var railRadius = Math.max(r, 3000);
    var nearTrains = [];
    for (var i = 0; i < trains.length; i++) {
      var td = haversineMeters(lat, lon, trains[i].lat, trains[i].lon);
      if (td <= railRadius) {
        trains[i]._distM = td;
        nearTrains.push(trains[i]);
      }
    }
    nearTrains.sort(function (a, b) { return a._distM - b._distM; });

    var allBuses = ntaVehicles.length > 0 ? ntaVehicles.concat(buses) : buses;
    for (var j = 0; j < allBuses.length; j++) {
      allBuses[j]._distM = haversineMeters(lat, lon, allBuses[j].lat, allBuses[j].lon);
    }
    allBuses.sort(function (a, b) { return a._distM - b._distM; });

    var keptTrains = nearTrains.slice(0, 6);
    var keptBuses = allBuses.slice(0, 28 - keptTrains.length);
    cb(null, keptTrains.concat(keptBuses));
  }

  httpGetJson(bustimesUrl, null, 7000, function (err, data) {
    if (!err && Array.isArray(data)) {
      for (var i = 0; i < data.length; i++) {
        var v = data[i];
        if (!v || !v.coordinates || v.coordinates.length < 2) continue;
        var vlon = Number(v.coordinates[0]);
        var vlat = Number(v.coordinates[1]);
        if (isNaN(vlat) || isNaN(vlon)) continue;
        var line = (v.service && v.service.line_name) ? String(v.service.line_name) : "BUS";
        var dest = v.destination ? String(v.destination) : "";
        var delayMin = (typeof v.delay === "number") ? Math.round(v.delay / 60) : 0;
        buses.push({
          lat: vlat,
          lon: vlon,
          mode: 0,
          heading: typeof v.heading === "number" ? v.heading : 0,
          delayMin: delayMin,
          isLive: true,
          route: line,
          dest: dest
        });
      }
    }
    finish();
  });

  httpGet(railUrl, null, 7000, function (err, xml) {
    if (!err && xml) {
      trains = parseIrishRailXml(xml);
    }
    finish();
  });

  if (ntaApiKey) {
    httpGetJson("https://api.nationaltransport.ie/gtfsr/v2/Vehicles?format=json",
                { "x-api-key": ntaApiKey }, 7000, function (err, data) {
      if (!err && data && Array.isArray(data.entity)) {
        for (var k = 0; k < data.entity.length; k++) {
          var ent = data.entity[k];
          var veh = ent && ent.vehicle;
          var pos = veh && veh.position;
          if (!pos || typeof pos.latitude !== "number" || typeof pos.longitude !== "number") continue;
          if (haversineMeters(lat, lon, pos.latitude, pos.longitude) <= r) {
            var rId = (veh.trip && veh.trip.route_id) ? String(veh.trip.route_id) : "TFI";
            var shortR = rId.split("_").pop().slice(0, 7);
            ntaVehicles.push({
              lat: pos.latitude,
              lon: pos.longitude,
              mode: 0,
              heading: typeof pos.bearing === "number" ? pos.bearing : 0,
              delayMin: 0,
              isLive: true,
              route: shortR || "TFI",
              dest: "NTA Live"
            });
          }
        }
      }
      finish();
    });
  }
}

function fetchDirections(fromLat, fromLon, toLat, toLon, itinIdx, cb) {
  var url = "https://api.transitous.org/api/v5/plan?fromPlace=" +
            fromLat.toFixed(5) + "," + fromLon.toFixed(5) +
            "&toPlace=" + toLat.toFixed(5) + "," + toLon.toFixed(5) +
            "&numItineraries=3&detailedTransfers=true";
  httpGetJson(url, null, 9500, function (err, data) {
    if (err || !data) {
      cb(err || new Error("Journey planner unavailable"));
      return;
    }
    var itins = data.itineraries || [];
    if (itins.length === 0) {
      cb(new Error("No transit routes found"));
      return;
    }
    var idx = Math.max(0, Math.min(itinIdx || 0, itins.length - 1));
    var it = itins[idx];
    var totalMin = Math.max(1, Math.round((it.duration || 0) / 60));
    var startStr = formatDublinClock(it.startTime);
    var endStr = formatDublinClock(it.endTime);
    var timeRange = (startStr && endStr) ? (startStr + " - " + endStr) : (totalMin + "m trip");

    var legs = [];
    var routePts = [];
    var anyLive = false;
    var rawLegs = it.legs || [];

    for (var i = 0; i < rawLegs.length && legs.length < 8; i++) {
      var l = rawLegs[i];
      var mode = normalizeMode(l.mode, l.routeShortName);
      if (l.realTime) anyLive = true;
      var durMin = Math.max(1, Math.round((l.duration || 0) / 60));
      var fromName = (l.from && l.from.name && l.from.name !== "START") ? l.from.name : "Here";
      var toName = (l.to && l.to.name && l.to.name !== "END") ? l.to.name : "Destination";
      var fLat = (l.from && typeof l.from.lat === "number") ? l.from.lat : fromLat;
      var fLon = (l.from && typeof l.from.lon === "number") ? l.from.lon : fromLon;
      var tLat = (l.to && typeof l.to.lat === "number") ? l.to.lat : toLat;
      var tLon = (l.to && typeof l.to.lon === "number") ? l.to.lon : toLon;
      var fromStopId = (l.from && l.from.stopId) ? String(l.from.stopId) : "";
      var badge = l.routeShortName || l.displayName || "";
      if (!badge) {
        if (mode === 4) badge = "WALK";
        else if (mode === 2) badge = "LUAS";
        else if (mode === 1) badge = "RAIL";
        else badge = "BUS";
      }

      var title = (mode === 4) ? ("Walk to " + toName) : (fromName + " -> " + toName);
      var lStart = formatDublinClock(l.startTime);
      var lEnd = formatDublinClock(l.endTime);
      var stopCount = (l.intermediateStops ? l.intermediateStops.length : 0) + 1;
      var sub;
      if (mode === 4) {
        sub = (lStart && lEnd) ? (lStart + " - " + lEnd) : "On foot";
      } else {
        sub = (lStart ? lStart + " " : "") + stopCount + " stop" + (stopCount === 1 ? "" : "s") +
              (l.headsign ? (" · " + l.headsign) : "");
      }

      var legPts = [];
      if (l.legGeometry && l.legGeometry.points) {
        legPts = mapData.decodePolyline(l.legGeometry.points, l.legGeometry.precision || 6);
        for (var p = 0; p < legPts.length; p++) {
          routePts.push(legPts[p]);
        }
      }
      if (legPts.length < 2) {
        legPts = [{ lat: fLat, lon: fLon }, { lat: tLat, lon: tLon }];
      }

      legs.push({
        badge: badge,
        title: title,
        subtitle: sub,
        headsign: l.headsign || "",
        fromName: fromName,
        fromStopId: fromStopId,
        fromLat: fLat,
        fromLon: fLon,
        toName: toName,
        toLat: tLat,
        toLon: tLon,
        durationMin: durMin,
        distanceM: Math.round(l.distance || 0),
        mode: mode,
        isLive: Boolean(l.realTime),
        pts: legPts
      });
    }

    cb(null, {
      itinIdx: idx,
      itinTotal: itins.length,
      totalMin: totalMin,
      departTime: startStr || "",
      arriveTime: endStr || "",
      timeRange: timeRange,
      transfers: typeof it.transfers === "number" ? it.transfers : 0,
      isLive: anyLive,
      legs: legs,
      routePts: routePts
    });
  });
}

function reverseAreaName(lat, lon, cb) {
  var url = "https://api.transitous.org/api/v1/reverse-geocode?place=" +
            lat.toFixed(5) + "," + lon.toFixed(5);
  httpGetJson(url, null, 5000, function (err, list) {
    if (err || !Array.isArray(list) || list.length === 0) {
      cb("Ireland");
      return;
    }
    var areas = list[0].areas || [];
    var city = "";
    for (var i = 0; i < areas.length; i++) {
      if (areas[i].default || areas[i].adminLevel === 7) {
        city = areas[i].name;
        break;
      }
    }
    if (!city && list[0].name) city = list[0].name;
    cb(city || "Ireland");
  });
}

module.exports = {
  formatDublinClock: formatDublinClock,
  haversineMeters: haversineMeters,
  normalizeMode: normalizeMode,
  fetchNearbyStops: fetchNearbyStops,
  fetchSavedStopsLive: fetchSavedStopsLive,
  fetchMapStopsOnly: fetchMapStopsOnly,
  fetchStopDetail: fetchStopDetail,
  fetchLiveVehicles: fetchLiveVehicles,
  fetchDirections: fetchDirections,
  reverseAreaName: reverseAreaName,
  parseIrishRailXml: parseIrishRailXml
};
