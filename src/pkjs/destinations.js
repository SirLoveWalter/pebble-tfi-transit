"use strict";

var transit = require("./transit_api");

var DEST_KEY = "tfi_destinations_v1";
var SAVED_STOPS_KEY = "tfi_saved_stops_v1";
var SETTINGS_KEY = "tfi_settings_v1";
var MAX_DESTS = 8;
var MAX_SAVED_STOPS = 8;

var _memStore = {};

function readStorage(key) {
  try {
    if (typeof localStorage !== "undefined" && localStorage) {
      return localStorage.getItem(key);
    }
  } catch (e) {}
  return _memStore[key] || null;
}

function writeStorage(key, val) {
  try {
    if (typeof localStorage !== "undefined" && localStorage) {
      localStorage.setItem(key, val);
      return;
    }
  } catch (e) {}
  _memStore[key] = val;
}

function regionalDefaults(lat, lon) {
  // Cork region
  if (lat < 52.3 && lon < -8.0) {
    return [
      { name: "Kent Station", subtitle: "Cork · Irish Rail", category: 4, lat: 51.9018, lon: -8.4582 },
      { name: "Cork Airport", subtitle: "TFI 225 / 226", category: 3, lat: 51.8413, lon: -8.4911 },
      { name: "UCC Campus", subtitle: "Western Road · Cork", category: 5, lat: 51.8935, lon: -8.4922 },
      { name: "Parnell Place", subtitle: "Bus Eireann Hub", category: 0, lat: 51.8992, lon: -8.4682 }
    ];
  }
  // Galway region
  if (lat > 53.1 && lon < -8.6) {
    return [
      { name: "Ceannt Station", subtitle: "Eyre Square · Rail & Bus", category: 4, lat: 53.2736, lon: -9.0470 },
      { name: "Univ of Galway", subtitle: "Newcastle · Galway", category: 5, lat: 53.2788, lon: -9.0604 },
      { name: "Salthill Prom", subtitle: "Galway Bay", category: 0, lat: 53.2602, lon: -9.0750 }
    ];
  }
  // Limerick region
  if (lat >= 52.4 && lat <= 52.9 && lon < -8.3) {
    return [
      { name: "Colbert Station", subtitle: "Limerick · Rail & Bus", category: 4, lat: 52.6587, lon: -8.6240 },
      { name: "Univ of Limerick", subtitle: "Castletroy · Bus 304", category: 5, lat: 52.6741, lon: -8.5719 },
      { name: "Shannon Airport", subtitle: "Bus Eireann 343", category: 3, lat: 52.7020, lon: -8.9248 }
    ];
  }
  // Default Dublin / All-Ireland hubs
  return [
    { name: "Heuston Station", subtitle: "Dublin · Rail & Luas", category: 4, lat: 53.3464, lon: -6.2925 },
    { name: "Dublin Airport", subtitle: "T1/T2 · Coach & Bus", category: 3, lat: 53.4264, lon: -6.2499 },
    { name: "Connolly Station", subtitle: "Dublin · DART & Rail", category: 4, lat: 53.3513, lon: -6.2496 },
    { name: "Trinity College", subtitle: "College Green · Dublin 2", category: 5, lat: 53.3443, lon: -6.2591 }
  ];
}

function normalizePastMinutes(v) {
  if (v === undefined || v === null || v === "") return 5;
  var n = parseInt(v, 10);
  if (isNaN(n)) return 5;
  if (n < 0) return 0;
  if (n > 60) return 60;
  return n;
}

function getSettings() {
  var def = {
    locationMode: "auto",
    customLat: 53.3498,
    customLon: -6.2603,
    customLabel: "Dublin",
    ntaApiKey: "",
    pastMinutes: 5
  };
  var raw = readStorage(SETTINGS_KEY);
  if (!raw) return def;
  try {
    var parsed = JSON.parse(raw);
    for (var k in parsed) {
      if (Object.prototype.hasOwnProperty.call(parsed, k)) {
        def[k] = parsed[k];
      }
    }
  } catch (e) {}
  def.pastMinutes = normalizePastMinutes(def.pastMinutes);
  return def;
}

function saveSettings(settings) {
  var out = {};
  if (settings && typeof settings === "object") {
    for (var k in settings) {
      if (Object.prototype.hasOwnProperty.call(settings, k)) {
        out[k] = settings[k];
      }
    }
  }
  out.pastMinutes = normalizePastMinutes(out.pastMinutes);
  writeStorage(SETTINGS_KEY, JSON.stringify(out));
}

function loadDestinations(anchorLat, anchorLon) {
  var raw = readStorage(DEST_KEY);
  if (raw) {
    try {
      var list = JSON.parse(raw);
      if (Array.isArray(list) && list.length > 0) {
        return list.slice(0, MAX_DESTS);
      }
    } catch (e) {}
  }
  var defs = regionalDefaults(anchorLat || 53.3498, anchorLon || -6.2603);
  saveDestinations(defs);
  return defs;
}

function saveDestinations(list) {
  var clean = (list || []).slice(0, MAX_DESTS);
  writeStorage(DEST_KEY, JSON.stringify(clean));
  return clean;
}

function addDestination(name, subtitle, lat, lon, category) {
  var list = loadDestinations(lat, lon);
  for (var i = 0; i < list.length; i++) {
    if (list[i].name.toLowerCase() === String(name).toLowerCase() ||
        transit.haversineMeters(list[i].lat, list[i].lon, lat, lon) < 60) {
      list[i].name = name;
      list[i].subtitle = subtitle || list[i].subtitle;
      list[i].lat = lat;
      list[i].lon = lon;
      if (typeof category === "number") list[i].category = category;
      return saveDestinations(list);
    }
  }
  if (list.length >= MAX_DESTS) {
    list.pop();
  }
  list.unshift({
    name: String(name || "Saved Spot").slice(0, 25),
    subtitle: String(subtitle || "Ireland").slice(0, 27),
    category: typeof category === "number" ? category : 0,
    lat: lat,
    lon: lon
  });
  return saveDestinations(list);
}

function getDestinationsWithDistance(userLat, userLon) {
  var list = loadDestinations(userLat, userLon);
  var out = [];
  for (var i = 0; i < list.length; i++) {
    var d = list[i];
    var distM = transit.haversineMeters(userLat, userLon, d.lat, d.lon);
    out.push({
      name: d.name,
      subtitle: d.subtitle || "Ireland",
      category: typeof d.category === "number" ? d.category : 0,
      lat: d.lat,
      lon: d.lon,
      dist100m: Math.max(1, Math.round(distM / 100))
    });
  }
  return out;
}

function stopNameMatches(a, b) {
  var na = String(a || "").trim().toLowerCase();
  var nb = String(b || "").trim().toLowerCase();
  if (!na || !nb) return false;
  return na === nb || na.indexOf(nb) === 0 || nb.indexOf(na) === 0;
}

function sanitizeStopEntry(s) {
  if (!s || typeof s.lat !== "number" || typeof s.lon !== "number" ||
      isNaN(s.lat) || isNaN(s.lon)) {
    return null;
  }
  return {
    stopId: s.stopId ? String(s.stopId) : "",
    stopName: String(s.stopName || s.name || "Stop").slice(0, 29),
    stopCode: String(s.stopCode || "").slice(0, 9),
    mode: typeof s.mode === "number" ? s.mode : 0,
    lat: s.lat,
    lon: s.lon
  };
}

function loadSavedStops() {
  var raw = readStorage(SAVED_STOPS_KEY);
  if (!raw) return [];
  try {
    var list = JSON.parse(raw);
    if (!Array.isArray(list)) return [];
    var out = [];
    for (var i = 0; i < list.length && out.length < MAX_SAVED_STOPS; i++) {
      var clean = sanitizeStopEntry(list[i]);
      if (clean) out.push(clean);
    }
    return out;
  } catch (e) {}
  return [];
}

function saveSavedStops(list) {
  var clean = [];
  var arr = Array.isArray(list) ? list : [];
  for (var i = 0; i < arr.length && clean.length < MAX_SAVED_STOPS; i++) {
    var item = sanitizeStopEntry(arr[i]);
    if (item) clean.push(item);
  }
  writeStorage(SAVED_STOPS_KEY, JSON.stringify(clean));
  return clean;
}

function stopMatchesEntry(entry, stopId, stopName, lat, lon) {
  if (!entry) return false;
  if (entry.stopId && stopId && String(entry.stopId) === String(stopId)) {
    return true;
  }
  var d = transit.haversineMeters(entry.lat, entry.lon, lat, lon);
  if (d < 15) return true;
  if (d < 40 && stopNameMatches(entry.stopName || entry.name, stopName)) {
    return true;
  }
  return false;
}

function isStopSaved(stopId, stopName, lat, lon) {
  var list = loadSavedStops();
  for (var i = 0; i < list.length; i++) {
    if (stopMatchesEntry(list[i], stopId, stopName, lat, lon)) {
      return true;
    }
  }
  return false;
}

function addSavedStop(stopObj) {
  var clean = sanitizeStopEntry(stopObj);
  if (!clean) return loadSavedStops();
  var list = loadSavedStops();
  for (var i = 0; i < list.length; i++) {
    if (stopMatchesEntry(list[i], clean.stopId, clean.stopName, clean.lat, clean.lon)) {
      list[i].stopId = clean.stopId || list[i].stopId;
      list[i].stopName = clean.stopName || list[i].stopName;
      list[i].stopCode = clean.stopCode || list[i].stopCode;
      list[i].mode = (typeof clean.mode === "number") ? clean.mode : list[i].mode;
      list[i].lat = clean.lat;
      list[i].lon = clean.lon;
      return saveSavedStops(list);
    }
  }
  if (list.length >= MAX_SAVED_STOPS) {
    list.pop();
  }
  list.unshift(clean);
  return saveSavedStops(list);
}

function removeSavedStop(stopId, stopName, lat, lon) {
  var list = loadSavedStops();
  var filtered = [];
  for (var i = 0; i < list.length; i++) {
    if (!stopMatchesEntry(list[i], stopId, stopName, lat, lon)) {
      filtered.push(list[i]);
    }
  }
  return saveSavedStops(filtered);
}

module.exports = {
  getSettings: getSettings,
  saveSettings: saveSettings,
  loadDestinations: loadDestinations,
  saveDestinations: saveDestinations,
  addDestination: addDestination,
  getDestinationsWithDistance: getDestinationsWithDistance,
  loadSavedStops: loadSavedStops,
  saveSavedStops: saveSavedStops,
  stopMatchesEntry: stopMatchesEntry,
  isStopSaved: isStopSaved,
  addSavedStop: addSavedStop,
  removeSavedStop: removeSavedStop
};
