"use strict";

var UA = "pebble-tfi-transit/1.0 (https://github.com/SirLoveWalter/pebble-tfi-transit)";

// Matches model.c Ireland fixed-point projection: 665m per 1e-5 lon, 1112m per 1e-5 lat
function latLonToMeters(lat, lon, origLat, origLon) {
  var dx = Math.round((lon - origLon) * 66500);
  var dy = Math.round((lat - origLat) * 111200);
  if (dx > 32000) dx = 32000;
  if (dx < -32000) dx = -32000;
  if (dy > 32000) dy = 32000;
  if (dy < -32000) dy = -32000;
  return { dx: dx, dy: dy };
}

function pushI16(arr, val) {
  var v = Math.round(val);
  if (v > 32767) v = 32767;
  if (v < -32768) v = -32768;
  arr.push(v & 0xff);
  arr.push((v >> 8) & 0xff);
}

function encodeAsciiBytes(str, maxLen) {
  var out = [];
  if (!str) return out;
  var s = String(str);
  for (var i = 0; i < s.length && out.length < maxLen; i++) {
    var c = s.charCodeAt(i);
    if (c >= 32 && c <= 126) {
      out.push(c);
    } else if (c === 225 || c === 193) {
      out.push(c === 193 ? 65 : 97);
    } else if (c === 233 || c === 201) {
      out.push(c === 201 ? 69 : 101);
    } else if (c === 237 || c === 205) {
      out.push(c === 205 ? 73 : 105);
    } else if (c === 243 || c === 211) {
      out.push(c === 211 ? 79 : 111);
    } else if (c === 250 || c === 218) {
      out.push(c === 218 ? 85 : 117);
    } else {
      out.push(32);
    }
  }
  return out;
}

function packMapStopsBlob(stops, origLat, origLon) {
  var chunks = [];
  var cur = [0];
  var count = 0;
  var maxStops = Math.min(stops.length, 40);

  for (var i = 0; i < maxStops; i++) {
    var s = stops[i];
    var m = latLonToMeters(s.lat, s.lon, origLat, origLon);
    var nameBytes = encodeAsciiBytes(s.name, 19);
    var recLen = 8 + nameBytes.length;

    if (cur.length + recLen > 960 && count > 0) {
      cur[0] = count;
      chunks.push(cur);
      cur = [0];
      count = 0;
    }
    pushI16(cur, m.dx);
    pushI16(cur, m.dy);
    cur.push((s.mode || 0) & 0xff);
    var eta = (typeof s.etaMins === "number" && s.etaMins >= 0 && s.etaMins < 254)
      ? Math.round(s.etaMins)
      : 255;
    cur.push(eta & 0xff);
    var nIdx = (typeof s.nearbyIdx === "number" && s.nearbyIdx >= 0) ? s.nearbyIdx : -1;
    cur.push(nIdx & 0xff);
    cur.push(nameBytes.length & 0xff);
    for (var j = 0; j < nameBytes.length; j++) cur.push(nameBytes[j]);
    count++;
  }
  if (count > 0 || chunks.length === 0) {
    cur[0] = count;
    chunks.push(cur);
  }
  return chunks;
}

function packVehiclesBlob(vehicles, origLat, origLon) {
  var chunks = [];
  var cur = [0];
  var count = 0;
  var maxVeh = Math.min(vehicles.length, 28);

  for (var i = 0; i < maxVeh; i++) {
    var v = vehicles[i];
    var m = latLonToMeters(v.lat, v.lon, origLat, origLon);
    var rBytes = encodeAsciiBytes(v.route || "", 7);
    var dBytes = encodeAsciiBytes(v.dest || "", 15);
    var recLen = 10 + rBytes.length + dBytes.length;

    if (cur.length + recLen > 960 && count > 0) {
      cur[0] = count;
      chunks.push(cur);
      cur = [0];
      count = 0;
    }
    pushI16(cur, m.dx);
    pushI16(cur, m.dy);
    cur.push((v.mode || 0) & 0xff);
    var hdg2 = Math.round((((v.heading || 0) % 360) + 360) % 360 / 2);
    if (hdg2 > 179) hdg2 = 179;
    cur.push(hdg2 & 0xff);
    var delay = Math.max(-120, Math.min(120, Math.round(v.delayMin || 0)));
    cur.push(delay & 0xff);
    cur.push(v.isLive ? 1 : 0);
    cur.push(rBytes.length & 0xff);
    for (var r = 0; r < rBytes.length; r++) cur.push(rBytes[r]);
    cur.push(dBytes.length & 0xff);
    for (var d = 0; d < dBytes.length; d++) cur.push(dBytes[d]);
    count++;
  }
  if (count > 0 || chunks.length === 0) {
    cur[0] = count;
    chunks.push(cur);
  }
  return chunks;
}

function packRoadsChunks(polylines, origLat, origLon) {
  var chunks = [];
  var cur = [0];
  var polyCount = 0;
  var totalPolys = 0;
  var totalVerts = 0;

  for (var i = 0; i < polylines.length && chunks.length < 10 && totalPolys < 155; i++) {
    var poly = polylines[i];
    var isArea = (poly.kind === 6 || poly.kind === 7);
    var minPts = isArea ? 3 : 2;
    if (!poly.pts || poly.pts.length < minPts) continue;

    var pts = poly.pts;
    var maxVertsPerPoly = isArea ? 44 : 50;
    if (pts.length > maxVertsPerPoly) {
      var sampled = [];
      var step = (pts.length - 1) / (maxVertsPerPoly - 1);
      for (var s = 0; s < maxVertsPerPoly - 1; s++) {
        sampled.push(pts[Math.floor(s * step)]);
      }
      sampled.push(pts[pts.length - 1]);
      pts = sampled;
    }
    if (totalVerts + pts.length > 940) continue;

    var byteLen = 2 + pts.length * 4;
    if (cur.length + byteLen > 760 && polyCount > 0) {
      cur[0] = polyCount;
      chunks.push(cur);
      cur = [0];
      polyCount = 0;
    }
    cur.push(poly.kind & 0xff);
    cur.push(pts.length & 0xff);
    for (var j = 0; j < pts.length; j++) {
      var m = latLonToMeters(pts[j].lat, pts[j].lon, origLat, origLon);
      pushI16(cur, m.dx);
      pushI16(cur, m.dy);
    }
    polyCount++;
    totalPolys++;
    totalVerts += pts.length;
  }

  if (polyCount > 0 || chunks.length === 0) {
    cur[0] = polyCount;
    chunks.push(cur);
  }
  return chunks;
}

function sampleRouteByLegs(legs, maxTotalPts) {
  var cap = maxTotalPts || 80;
  var list = legs || [];
  var rawLists = [];
  var quotas = [];
  var used = 0;

  for (var i = 0; i < list.length; i++) {
    var leg = list[i];
    var raw = (leg && leg.pts && leg.pts.length >= 2)
      ? leg.pts
      : ((leg && typeof leg.fromLat === "number" && typeof leg.fromLon === "number" &&
          typeof leg.toLat === "number" && typeof leg.toLon === "number")
          ? [{ lat: leg.fromLat, lon: leg.fromLon }, { lat: leg.toLat, lon: leg.toLon }]
          : []);
    rawLists.push(raw);
    if (raw.length < 2) {
      quotas.push(0);
    } else {
      var minQ = (leg.mode === 4) ? 14 : 4;
      var q = Math.min(raw.length, minQ);
      quotas.push(q);
      used += q;
    }
  }

  while (used > cap) {
    var reduced = false;
    for (var rPass = 0; rPass < 2 && used > cap; rPass++) {
      for (var ri = 0; ri < quotas.length && used > cap; ri++) {
        var minFloor = (rPass === 0 && list[ri] && list[ri].mode === 4) ? 4 : 2;
        if (quotas[ri] > minFloor) {
          quotas[ri]--;
          used--;
          reduced = true;
        }
      }
    }
    if (!reduced) break;
  }

  var extraNeed = [];
  var totalExtra = 0;
  for (var ei = 0; ei < rawLists.length; ei++) {
    var need = Math.max(0, rawLists[ei].length - quotas[ei]);
    extraNeed.push(need);
    totalExtra += need;
  }

  var rem = cap - used;
  if (rem > 0 && totalExtra > 0) {
    for (var ai = 0; ai < quotas.length; ai++) {
      if (extraNeed[ai] > 0) {
        var add = Math.min(extraNeed[ai], Math.floor((rem * extraNeed[ai]) / totalExtra));
        quotas[ai] += add;
        used += add;
      }
    }
    var rem2 = cap - used;
    for (var prefWalk = 0; prefWalk < 2 && rem2 > 0; prefWalk++) {
      for (var gi = 0; gi < quotas.length && rem2 > 0; gi++) {
        var isWalk = Boolean(list[gi] && list[gi].mode === 4);
        if (prefWalk === 0 && !isWalk) continue;
        if (quotas[gi] < rawLists[gi].length) {
          quotas[gi]++;
          used++;
          rem2--;
        }
      }
    }
  }

  var combinedPts = [];
  var ranges = [];
  for (var li = 0; li < rawLists.length; li++) {
    var src = rawLists[li];
    var target = quotas[li];
    var start = combinedPts.length;
    if (src.length < 2 || target <= 0) {
      ranges.push({ start: start, count: 0 });
      continue;
    }
    if (src.length <= target) {
      for (var k = 0; k < src.length; k++) {
        combinedPts.push(src[k]);
      }
      ranges.push({ start: start, count: src.length });
    } else {
      for (var s = 0; s < target; s++) {
        var idx = Math.round((s * (src.length - 1)) / (target - 1));
        combinedPts.push(src[idx]);
      }
      ranges.push({ start: start, count: target });
    }
  }

  return { pts: combinedPts, ranges: ranges };
}

function packRoutePolyBlob(pts, origLat, origLon) {
  var sampled = [];
  if (pts && pts.length > 0) {
    if (pts.length <= 80) {
      sampled = pts.slice();
    } else {
      for (var i = 0; i < 80; i++) {
        var idx = Math.round((i * (pts.length - 1)) / 79);
        sampled.push(pts[idx]);
      }
    }
  }
  var chunks = [];
  var cur = [0];
  var count = 0;
  for (var j = 0; j < sampled.length; j++) {
    if (cur.length + 4 > 760 && count > 0) {
      cur[0] = count;
      chunks.push(cur);
      cur = [0];
      count = 0;
    }
    var m = latLonToMeters(sampled[j].lat, sampled[j].lon, origLat, origLon);
    pushI16(cur, m.dx);
    pushI16(cur, m.dy);
    count++;
  }
  if (count > 0 || chunks.length === 0) {
    cur[0] = count;
    chunks.push(cur);
  }
  return chunks;
}

function decodePolyline(encoded, precision) {
  if (!encoded) return [];
  var factor = Math.pow(10, precision || 6);
  var pts = [];
  var index = 0;
  var lat = 0;
  var lon = 0;

  while (index < encoded.length) {
    var b;
    var shift = 0;
    var result = 0;
    do {
      b = encoded.charCodeAt(index++) - 63;
      result |= (b & 0x1f) << shift;
      shift += 5;
    } while (b >= 0x20 && index < encoded.length);
    var dlat = (result & 1) ? ~(result >> 1) : (result >> 1);
    lat += dlat;

    shift = 0;
    result = 0;
    do {
      b = encoded.charCodeAt(index++) - 63;
      result |= (b & 0x1f) << shift;
      shift += 5;
    } while (b >= 0x20 && index < encoded.length);
    var dlon = (result & 1) ? ~(result >> 1) : (result >> 1);
    lon += dlon;

    pts.push({ lat: lat / factor, lon: lon / factor });
  }
  return pts;
}

function perpDistSqMeters(p, a, b, origLat, origLon) {
  var pm = latLonToMeters(p.lat, p.lon, origLat, origLon);
  var am = latLonToMeters(a.lat, a.lon, origLat, origLon);
  var bm = latLonToMeters(b.lat, b.lon, origLat, origLon);
  var dx = bm.dx - am.dx;
  var dy = bm.dy - am.dy;
  if (dx === 0 && dy === 0) {
    var ux = pm.dx - am.dx;
    var uy = pm.dy - am.dy;
    return ux * ux + uy * uy;
  }
  var t = ((pm.dx - am.dx) * dx + (pm.dy - am.dy) * dy) / (dx * dx + dy * dy);
  if (t < 0) t = 0;
  if (t > 1) t = 1;
  var px = am.dx + t * dx;
  var py = am.dy + t * dy;
  var ex = pm.dx - px;
  var ey = pm.dy - py;
  return ex * ex + ey * ey;
}

function douglasPeucker(pts, epsM, origLat, origLon) {
  if (!pts || pts.length <= 2) return pts || [];
  var epsSq = epsM * epsM;
  var stack = [[0, pts.length - 1]];
  var keep = new Array(pts.length);
  for (var k = 0; k < pts.length; k++) keep[k] = false;
  keep[0] = true;
  keep[pts.length - 1] = true;

  while (stack.length > 0) {
    var seg = stack.pop();
    var start = seg[0];
    var end = seg[1];
    var maxDist = 0;
    var maxIdx = -1;
    for (var i = start + 1; i < end; i++) {
      var d2 = perpDistSqMeters(pts[i], pts[start], pts[end], origLat, origLon);
      if (d2 > maxDist) {
        maxDist = d2;
        maxIdx = i;
      }
    }
    if (maxDist > epsSq && maxIdx !== -1) {
      keep[maxIdx] = true;
      stack.push([start, maxIdx]);
      stack.push([maxIdx, end]);
    }
  }
  var res = [];
  for (var j = 0; j < pts.length; j++) {
    if (keep[j]) res.push(pts[j]);
  }
  return res;
}

// =========================================================================
// Pure-ES5 OpenFreeMap MVT (.pbf) Vector Tile Decoder (transportation + water + parks)
// =========================================================================

var TILE_TMPL_KEY = "tfi_mvt_tmpl_v1";
var _tileTemplate = "https://tiles.openfreemap.org/planet/20261122_124456_pt/{z}/{x}/{y}.pbf";
var _tileTemplateFetchedAt = 0;
var _tileTemplateLoaded = false;
var _tileTemplateRefreshing = false;
var _tileCache = {};
var _tileCacheKeys = [];

function loadStoredTileTemplate() {
  if (_tileTemplateLoaded) return;
  _tileTemplateLoaded = true;
  try {
    if (typeof localStorage !== "undefined" && localStorage) {
      var raw = localStorage.getItem(TILE_TMPL_KEY);
      if (raw) {
        var parsed = JSON.parse(raw);
        if (parsed && parsed.tmpl) {
          _tileTemplate = parsed.tmpl;
          _tileTemplateFetchedAt = parsed.ts || 0;
        }
      }
    }
  } catch (e) {}
}

function saveStoredTileTemplate(tmpl) {
  _tileTemplate = tmpl;
  _tileTemplateFetchedAt = Date.now();
  try {
    if (typeof localStorage !== "undefined" && localStorage) {
      localStorage.setItem(TILE_TMPL_KEY, JSON.stringify({
        tmpl: _tileTemplate,
        ts: _tileTemplateFetchedAt
      }));
    }
  } catch (e) {}
}

function refreshTileTemplate(cb) {
  if (_tileTemplateRefreshing && !cb) return;
  _tileTemplateRefreshing = true;
  var xhr = new XMLHttpRequest();
  xhr.open("GET", "https://tiles.openfreemap.org/planet", true);
  try { xhr.setRequestHeader("User-Agent", UA); } catch (e) {}
  xhr.timeout = 4000;
  xhr.onreadystatechange = function () {
    if (xhr.readyState !== 4) return;
    _tileTemplateRefreshing = false;
    if (xhr.status >= 200 && xhr.status < 300) {
      try {
        var tj = JSON.parse(xhr.responseText);
        if (tj && Array.isArray(tj.tiles) && tj.tiles[0]) {
          saveStoredTileTemplate(tj.tiles[0]);
        }
      } catch (e) {}
    }
    if (cb) cb(_tileTemplate);
  };
  xhr.ontimeout = function () { _tileTemplateRefreshing = false; if (cb) cb(_tileTemplate); };
  xhr.onerror = function () { _tileTemplateRefreshing = false; if (cb) cb(_tileTemplate); };
  xhr.send(null);
}

function readVarint(buf, posObj) {
  var val = 0;
  var factor = 1;
  var i = posObj.pos;
  while (i < buf.length) {
    var b = buf[i++];
    val += (b & 0x7f) * factor;
    if ((b & 0x80) === 0) {
      posObj.pos = i;
      return val;
    }
    factor *= 128;
  }
  posObj.pos = i;
  return val;
}

function skipField(buf, posObj, wireType) {
  if (wireType === 0) {
    readVarint(buf, posObj);
  } else if (wireType === 1) {
    posObj.pos += 8;
  } else if (wireType === 2) {
    var ln = readVarint(buf, posObj);
    posObj.pos += ln;
  } else if (wireType === 5) {
    posObj.pos += 4;
  } else {
    posObj.pos = buf.length;
  }
}

function readAscii(buf, start, end) {
  var s = "";
  for (var i = start; i < end; i++) {
    var c = buf[i];
    if (c < 128) s += String.fromCharCode(c);
  }
  return s;
}

function decodeMvtValue(buf, start, end) {
  var p = { pos: start };
  while (p.pos < end) {
    var tag = readVarint(buf, p);
    var fno = tag >>> 3;
    var wt = tag & 7;
    if (fno === 1 && wt === 2) {
      var ln = readVarint(buf, p);
      var s = readAscii(buf, p.pos, p.pos + ln);
      p.pos += ln;
      return s;
    } else if ((fno === 4 || fno === 5 || fno === 6) && wt === 0) {
      return readVarint(buf, p);
    } else if (fno === 7 && wt === 0) {
      return readVarint(buf, p) !== 0;
    } else {
      skipField(buf, p, wt);
    }
  }
  return null;
}

function tileXYToLatLon(z, xTile, yTile, tx, ty, extent) {
  var nTiles = 1 << z;
  var lon = (xTile + tx / extent) / nTiles * 360 - 180;
  var merc = Math.PI - 2 * Math.PI * (yTile + ty / extent) / nTiles;
  var lat = (180 / Math.PI) * Math.atan(0.5 * (Math.exp(merc) - Math.exp(-merc)));
  return { lat: lat, lon: lon };
}

function latLonToTileXY(lat, lon, z) {
  var nTiles = 1 << z;
  var x = Math.floor((lon + 180) / 360 * nTiles);
  var latRad = lat * Math.PI / 180;
  var y = Math.floor((1 - Math.log(Math.tan(latRad) + 1 / Math.cos(latRad)) / Math.PI) / 2 * nTiles);
  return { x: x, y: y };
}

function isWantedMvtLayer(name) {
  return name === "transportation" || name === "waterway" ||
         name === "water" || name === "landcover" || name === "park";
}

function classifyMvtFeature(layerName, tags, ftype) {
  if (layerName === "waterway" && ftype === 2) {
    var wc = tags["class"] || "";
    if (wc === "river" || wc === "canal" || wc === "stream") {
      return 3; // ROAD_WATER
    }
    return 0;
  }
  if (layerName === "water" && ftype === 3) {
    var wr = tags["class"] || "";
    if (wr === "river" || wr === "canal" || wr === "dock" ||
        wr === "lake" || wr === "pond" || wr === "ocean") {
      return 6; // ROAD_WATER_AREA
    }
    return 0;
  }
  if (layerName === "landcover" && ftype === 3) {
    var lsub = tags["subclass"] || "";
    var lcls = tags["class"] || "";
    if (lsub === "park" || lsub === "recreation_ground" || lsub === "wood" ||
        lsub === "forest" || lsub === "grass" || lsub === "meadow" ||
        lsub === "garden" || lcls === "wood") {
      return 7; // ROAD_PARK
    }
    return 0;
  }
  if (layerName === "park" && ftype === 3) {
    return 7; // ROAD_PARK
  }
  if (layerName === "transportation" && ftype === 2) {
    var cls = tags["class"] || "";
    var sub = tags["subclass"] || "";
    if (sub === "tram" || sub === "light_rail" || cls === "transit") return 5; // ROAD_TRAM
    if (cls === "rail") return 4; // ROAD_RAIL
    if (cls === "motorway" || cls === "trunk" || cls === "primary" || cls === "secondary") {
      return 1; // ROAD_MAJOR
    }
    if (cls === "tertiary" || cls === "minor") return 2; // ROAD_MINOR
    if (cls === "service" || cls === "pier" ||
        (cls === "path" && (sub === "pedestrian" || sub === "footway"))) {
      return 8; // ROAD_PATH
    }
  }
  return 0;
}

function decodeMvtLayer(buf, start, end, z, xTile, yTile, outPolys) {
  // Pass 1: O(1) skip unwanted layers (~89% of tile bytes) before parsing features
  var name = "";
  var extent = 4096;
  var keys = [];
  var vals = [];
  var feats = [];
  var p = { pos: start };

  while (p.pos < end) {
    var tag = readVarint(buf, p);
    var fno = tag >>> 3;
    var wt = tag & 7;
    if (fno === 1 && wt === 2) {
      var nlen = readVarint(buf, p);
      name = readAscii(buf, p.pos, p.pos + nlen);
      p.pos += nlen;
      if (!isWantedMvtLayer(name)) return;
    } else if (fno === 2 && wt === 2) {
      var flen = readVarint(buf, p);
      feats.push([p.pos, p.pos + flen]);
      p.pos += flen;
    } else if (fno === 3 && wt === 2) {
      var klen = readVarint(buf, p);
      keys.push(readAscii(buf, p.pos, p.pos + klen));
      p.pos += klen;
    } else if (fno === 4 && wt === 2) {
      var vlen = readVarint(buf, p);
      vals.push(decodeMvtValue(buf, p.pos, p.pos + vlen));
      p.pos += vlen;
    } else if (fno === 5 && wt === 0) {
      extent = readVarint(buf, p) || 4096;
    } else {
      skipField(buf, p, wt);
    }
  }

  if (!isWantedMvtLayer(name)) return;
  var isPolyLayer = (name === "water" || name === "landcover" || name === "park");

  // Pass 2: parse LineStrings and exterior Polygon rings
  for (var fi = 0; fi < feats.length; fi++) {
    var fs = feats[fi][0];
    var fe = feats[fi][1];
    var fp = { pos: fs };
    var ftype = 0;
    var tagSlice = null;
    var geomSlice = null;

    while (fp.pos < fe) {
      var ftag = readVarint(buf, fp);
      var ffno = ftag >>> 3;
      var fwt = ftag & 7;
      if (ffno === 2 && fwt === 2) {
        var tlen = readVarint(buf, fp);
        tagSlice = [fp.pos, fp.pos + tlen];
        fp.pos += tlen;
      } else if (ffno === 3 && fwt === 0) {
        ftype = readVarint(buf, fp);
      } else if (ffno === 4 && fwt === 2) {
        var glen = readVarint(buf, fp);
        geomSlice = [fp.pos, fp.pos + glen];
        fp.pos += glen;
      } else {
        skipField(buf, fp, fwt);
      }
    }

    if ((isPolyLayer && ftype !== 3) || (!isPolyLayer && ftype !== 2) || !geomSlice || !tagSlice) {
      continue;
    }

    var tags = {};
    var tp = { pos: tagSlice[0] };
    while (tp.pos < tagSlice[1]) {
      var ki = readVarint(buf, tp);
      var vi = readVarint(buf, tp);
      if (ki < keys.length && vi < vals.length) {
        tags[keys[ki]] = vals[vi];
      }
    }

    var kind = classifyMvtFeature(name, tags, ftype);
    if (kind === 0) continue;

    var isArea = (kind === 6 || kind === 7);
    var gp = { pos: geomSlice[0] };
    var cx = 0;
    var cy = 0;
    var curPts = [];
    var rawRing = [];

    while (gp.pos < geomSlice[1]) {
      var cmdInt = readVarint(buf, gp);
      var cmdId = cmdInt & 7;
      var cmdCount = cmdInt >>> 3;
      if (cmdId === 1) { // MoveTo
        for (var m = 0; m < cmdCount && gp.pos < geomSlice[1]; m++) {
          if (!isArea && curPts.length >= 2) {
            outPolys.push({ kind: kind, pts: curPts });
          }
          curPts = [];
          rawRing = [];
          var dx1 = readVarint(buf, gp);
          var dy1 = readVarint(buf, gp);
          cx += (dx1 >>> 1) ^ -(dx1 & 1);
          cy += (dy1 >>> 1) ^ -(dy1 & 1);
          if (isArea) {
            rawRing.push([cx, cy]);
          } else {
            curPts.push(tileXYToLatLon(z, xTile, yTile, cx, cy, extent));
          }
        }
      } else if (cmdId === 2) { // LineTo
        for (var l = 0; l < cmdCount && gp.pos < geomSlice[1]; l++) {
          var dx2 = readVarint(buf, gp);
          var dy2 = readVarint(buf, gp);
          cx += (dx2 >>> 1) ^ -(dx2 & 1);
          cy += (dy2 >>> 1) ^ -(dy2 & 1);
          if (isArea) {
            rawRing.push([cx, cy]);
          } else {
            curPts.push(tileXYToLatLon(z, xTile, yTile, cx, cy, extent));
          }
        }
      } else if (cmdId === 7) { // ClosePath
        if (isArea) {
          if (rawRing.length >= 3) {
            // MVT exterior rings have positive clockwise shoelace area in tile coordinates (y down)
            var area2 = 0;
            for (var ri = 0; ri < rawRing.length; ri++) {
              var a = rawRing[ri];
              var b = rawRing[(ri + 1) % rawRing.length];
              area2 += (a[0] * b[1] - b[0] * a[1]);
            }
            if (area2 > 80) {
              var latLonRing = [];
              for (var rj = 0; rj < rawRing.length; rj++) {
                latLonRing.push(tileXYToLatLon(z, xTile, yTile, rawRing[rj][0], rawRing[rj][1], extent));
              }
              outPolys.push({ kind: kind, pts: latLonRing });
            }
          }
          rawRing = [];
        } else {
          if (curPts.length >= 2) {
            outPolys.push({ kind: kind, pts: curPts });
          }
          curPts = [];
        }
      }
    }
    if (!isArea && curPts.length >= 2) {
      outPolys.push({ kind: kind, pts: curPts });
    }
  }
}

function decodeMvtTile(bytes, z, xTile, yTile) {
  var polys = [];
  var p = { pos: 0 };
  while (p.pos < bytes.length) {
    var tag = readVarint(bytes, p);
    var fno = tag >>> 3;
    var wt = tag & 7;
    if (fno === 3 && wt === 2) {
      var ln = readVarint(bytes, p);
      decodeMvtLayer(bytes, p.pos, p.pos + ln, z, xTile, yTile, polys);
      p.pos += ln;
    } else {
      skipField(bytes, p, wt);
    }
  }
  return polys;
}

function clipEdge(pts, insideFn, intersectFn) {
  if (!pts || pts.length === 0) return [];
  var out = [];
  var prev = pts[pts.length - 1];
  var prevIn = insideFn(prev);
  for (var i = 0; i < pts.length; i++) {
    var cur = pts[i];
    var curIn = insideFn(cur);
    if (curIn) {
      if (!prevIn) out.push(intersectFn(prev, cur));
      out.push(cur);
    } else if (prevIn) {
      out.push(intersectFn(prev, cur));
    }
    prev = cur;
    prevIn = curIn;
  }
  return out;
}

function clipPolygonToBox(pts, box) {
  var r = clipEdge(pts,
    function (p) { return p.dx >= -box; },
    function (a, b) {
      var t = (-box - a.dx) / ((b.dx - a.dx) || 1e-9);
      return { dx: -box, dy: a.dy + t * (b.dy - a.dy) };
    });
  r = clipEdge(r,
    function (p) { return p.dx <= box; },
    function (a, b) {
      var t = (box - a.dx) / ((b.dx - a.dx) || 1e-9);
      return { dx: box, dy: a.dy + t * (b.dy - a.dy) };
    });
  r = clipEdge(r,
    function (p) { return p.dy >= -box; },
    function (a, b) {
      var t = (-box - a.dy) / ((b.dy - a.dy) || 1e-9);
      return { dx: a.dx + t * (b.dx - a.dx), dy: -box };
    });
  r = clipEdge(r,
    function (p) { return p.dy <= box; },
    function (a, b) {
      var t = (box - a.dy) / ((b.dy - a.dy) || 1e-9);
      return { dx: a.dx + t * (b.dx - a.dx), dy: box };
    });
  return r;
}

function clipSegmentToBox(ax, ay, bx, by, box) {
  var t0 = 0;
  var t1 = 1;
  var dx = bx - ax;
  var dy = by - ay;
  var checks = [
    [-dx, ax + box],
    [dx, box - ax],
    [-dy, ay + box],
    [dy, box - ay]
  ];
  for (var i = 0; i < 4; i++) {
    var p = checks[i][0];
    var q = checks[i][1];
    if (p === 0) {
      if (q < 0) return null;
    } else {
      var r = q / p;
      if (p < 0) {
        if (r > t1) return null;
        if (r > t0) t0 = r;
      } else {
        if (r < t0) return null;
        if (r < t1) t1 = r;
      }
    }
  }
  return [
    { dx: ax + t0 * dx, dy: ay + t0 * dy },
    { dx: ax + t1 * dx, dy: ay + t1 * dy }
  ];
}

function clipPolylineToBox(mPts, box) {
  var out = [];
  var cur = [];
  for (var i = 1; i < mPts.length; i++) {
    var seg = clipSegmentToBox(mPts[i - 1].dx, mPts[i - 1].dy, mPts[i].dx, mPts[i].dy, box);
    if (seg) {
      if (cur.length === 0) {
        cur.push(seg[0], seg[1]);
      } else {
        var last = cur[cur.length - 1];
        if (Math.abs(last.dx - seg[0].dx) < 1 && Math.abs(last.dy - seg[0].dy) < 1) {
          cur.push(seg[1]);
        } else {
          out.push(cur);
          cur = [seg[0], seg[1]];
        }
      }
    } else if (cur.length >= 2) {
      out.push(cur);
      cur = [];
    }
  }
  if (cur.length >= 2) out.push(cur);
  return out;
}

function stitchMeterPolys(polys, snapM, maxPts) {
  var snap = snapM || 3;
  var cap = maxPts || 40;
  function keyFn(p) {
    return Math.round(p.dx / snap) + "," + Math.round(p.dy / snap);
  }
  var adj = {};
  var used = new Array(polys.length);
  for (var i = 0; i < polys.length; i++) {
    used[i] = false;
    var pts = polys[i];
    if (!pts || pts.length < 2) {
      used[i] = true;
      continue;
    }
    var ks = keyFn(pts[0]);
    var ke = keyFn(pts[pts.length - 1]);
    if (!adj[ks]) adj[ks] = [];
    adj[ks].push({ idx: i, end: 0 });
    if (ke !== ks) {
      if (!adj[ke]) adj[ke] = [];
      adj[ke].push({ idx: i, end: 1 });
    }
  }

  function unitDir(a, b) {
    var dx = b.dx - a.dx;
    var dy = b.dy - a.dy;
    var len = Math.sqrt(dx * dx + dy * dy) || 1;
    return [dx / len, dy / len];
  }

  function findBestNext(chain, atStart) {
    var tip = atStart ? chain[0] : chain[chain.length - 1];
    var prev = atStart ? chain[1] : chain[chain.length - 2];
    var curDir = unitDir(prev, tip);
    var cands = adj[keyFn(tip)];
    if (!cands) return null;
    var best = null;
    var bestDot = 0.25;
    for (var ci = 0; ci < cands.length; ci++) {
      var c = cands[ci];
      if (used[c.idx]) continue;
      var cp = polys[c.idx];
      var nextDir = (c.end === 0)
        ? unitDir(cp[0], cp[1])
        : unitDir(cp[cp.length - 1], cp[cp.length - 2]);
      var dot = curDir[0] * nextDir[0] + curDir[1] * nextDir[1];
      if (dot > bestDot) {
        bestDot = dot;
        best = c;
      }
    }
    return best;
  }

  var merged = [];
  for (var idx = 0; idx < polys.length; idx++) {
    if (used[idx]) continue;
    used[idx] = true;
    var chain = polys[idx].slice();
    while (chain.length < cap) {
      var nxt = findBestNext(chain, false);
      if (!nxt) break;
      used[nxt.idx] = true;
      var np = polys[nxt.idx];
      if (nxt.end === 0) {
        for (var j = 1; j < np.length; j++) chain.push(np[j]);
      } else {
        for (var k = np.length - 2; k >= 0; k--) chain.push(np[k]);
      }
    }
    while (chain.length < cap) {
      var prv = findBestNext(chain, true);
      if (!prv) break;
      used[prv.idx] = true;
      var pp = polys[prv.idx];
      if (prv.end === 1) {
        for (var m = pp.length - 2; m >= 0; m--) chain.unshift(pp[m]);
      } else {
        for (var n = 1; n < pp.length; n++) chain.unshift(pp[n]);
      }
    }
    merged.push(chain);
  }
  return merged;
}

function perpDistSqXY(p, a, b) {
  var dx = b.dx - a.dx;
  var dy = b.dy - a.dy;
  if (dx === 0 && dy === 0) {
    var ux = p.dx - a.dx;
    var uy = p.dy - a.dy;
    return ux * ux + uy * uy;
  }
  var t = ((p.dx - a.dx) * dx + (p.dy - a.dy) * dy) / (dx * dx + dy * dy);
  if (t < 0) t = 0;
  if (t > 1) t = 1;
  var ex = p.dx - (a.dx + t * dx);
  var ey = p.dy - (a.dy + t * dy);
  return ex * ex + ey * ey;
}

function douglasPeuckerMeters(pts, epsM) {
  if (!pts || pts.length <= 2) return pts || [];
  var epsSq = epsM * epsM;
  var stack = [[0, pts.length - 1]];
  var keep = new Array(pts.length);
  for (var k = 0; k < pts.length; k++) keep[k] = false;
  keep[0] = true;
  keep[pts.length - 1] = true;

  while (stack.length > 0) {
    var seg = stack.pop();
    var start = seg[0];
    var end = seg[1];
    var maxDist = 0;
    var maxIdx = -1;
    for (var i = start + 1; i < end; i++) {
      var d2 = perpDistSqXY(pts[i], pts[start], pts[end]);
      if (d2 > maxDist) {
        maxDist = d2;
        maxIdx = i;
      }
    }
    if (maxDist > epsSq && maxIdx !== -1) {
      keep[maxIdx] = true;
      stack.push([start, maxIdx]);
      stack.push([maxIdx, end]);
    }
  }
  var res = [];
  for (var j = 0; j < pts.length; j++) {
    if (keep[j]) res.push(pts[j]);
  }
  return res;
}

function getTileTemplateImmediate() {
  loadStoredTileTemplate();
  var now = Date.now();
  if (_tileTemplateFetchedAt === 0 || (now - _tileTemplateFetchedAt) > 86400000) {
    refreshTileTemplate(null);
  }
  return _tileTemplate;
}

function fetchSingleMvtTile(tmpl, z, x, y, cb, didRetry) {
  var key = z + "/" + x + "/" + y;
  if (_tileCache[key]) {
    cb(null, _tileCache[key]);
    return;
  }
  var url = tmpl.replace("{z}", String(z)).replace("{x}", String(x)).replace("{y}", String(y));
  var xhr = new XMLHttpRequest();
  xhr.open("GET", url, true);
  xhr.responseType = "arraybuffer";
  try { xhr.setRequestHeader("User-Agent", UA); } catch (e) {}
  xhr.timeout = 8000;
  xhr.onreadystatechange = function () {
    if (xhr.readyState !== 4) return;
    if (xhr.status >= 200 && xhr.status < 300 && xhr.response) {
      try {
        var bytes = new Uint8Array(xhr.response);
        var polys = decodeMvtTile(bytes, z, x, y);
        _tileCache[key] = polys;
        _tileCacheKeys.push(key);
        if (_tileCacheKeys.length > 36) {
          var old = _tileCacheKeys.shift();
          delete _tileCache[old];
        }
        cb(null, polys);
      } catch (err) {
        cb(err, []);
      }
    } else if ((xhr.status === 404 || xhr.status === 410) && !didRetry) {
      refreshTileTemplate(function (newTmpl) {
        fetchSingleMvtTile(newTmpl, z, x, y, cb, true);
      });
    } else if (xhr.status >= 500 && !didRetry) {
      setTimeout(function () {
        fetchSingleMvtTile(tmpl, z, x, y, cb, true);
      }, 250);
    } else {
      cb(new Error("MVT HTTP " + xhr.status), []);
    }
  };
  xhr.ontimeout = function () {
    if (!didRetry) {
      setTimeout(function () {
        fetchSingleMvtTile(tmpl, z, x, y, cb, true);
      }, 250);
    } else {
      cb(new Error("MVT timeout"), []);
    }
  };
  xhr.onerror = function () {
    if (!didRetry) {
      setTimeout(function () {
        fetchSingleMvtTile(tmpl, z, x, y, cb, true);
      }, 250);
    } else {
      cb(new Error("MVT network error"), []);
    }
  };
  xhr.send(null);
}

function classifyQuad(dx, dy, bestD2, thresh) {
  if (bestD2 < thresh * thresh) return 0; // CENTER
  if (dy >= 0) {
    return (dx < 0) ? 1 : 2; // NW : NE
  }
  return (dx < 0) ? 3 : 4;   // SW : SE
}

function fetchMapRoads(lat, lon, radiusM, cb) {
  var r = Math.max(550, Math.min(3600, radiusM || 900));
  var z;
  var spanM;
  var epsLine;
  var epsArea;
  var minStubM;
  var snapM;

  if (r <= 1050) {
    z = 14;
    spanM = Math.min(Math.max(r * 0.85, 680), 710);
    epsLine = 7;
    epsArea = 12;
    minStubM = 18;
    snapM = 3;
  } else if (r <= 1850) {
    z = 13;
    spanM = Math.min(Math.max(r * 0.90, 1200), 1400);
    epsLine = 14;
    epsArea = 22;
    minStubM = 40;
    snapM = 6;
  } else {
    z = 12;
    spanM = Math.min(Math.max(r * 0.95, 2200), 2800);
    epsLine = 26;
    epsArea = 40;
    minStubM = 80;
    snapM = 12;
  }

  var dlat = spanM / 111200;
  var dlon = spanM / 66500;
  var nw = latLonToTileXY(lat + dlat, lon - dlon, z);
  var se = latLonToTileXY(lat - dlat, lon + dlon, z);

  var tiles = [];
  for (var tx = nw.x; tx <= se.x; tx++) {
    for (var ty = nw.y; ty <= se.y; ty++) {
      var ctr = tileXYToLatLon(z, tx + 0.5, ty + 0.5, 0, 0, 1);
      var cm = latLonToMeters(ctr.lat, ctr.lon, lat, lon);
      tiles.push({ x: tx, y: ty, d2: cm.dx * cm.dx + cm.dy * cm.dy });
    }
  }
  if (tiles.length === 0) {
    var centerTile = latLonToTileXY(lat, lon, z);
    tiles.push({ x: centerTile.x, y: centerTile.y, d2: 0 });
  }
  tiles.sort(function (a, b) { return a.d2 - b.d2; });
  if (tiles.length > 4) tiles.length = 4;

  var tmpl = getTileTemplateImmediate();
  var pending = tiles.length;
  var rawPolys = [];
  var anyOk = false;

  for (var i = 0; i < tiles.length; i++) {
    fetchSingleMvtTile(tmpl, z, tiles[i].x, tiles[i].y, function (err, tPolys) {
      if (!err && tPolys) {
        anyOk = true;
        for (var j = 0; j < tPolys.length; j++) {
          rawPolys.push(tPolys[j]);
        }
      }
      pending--;
      if (pending > 0) return;

      if (!anyOk) {
        cb(new Error("Failed to fetch map tiles"), [], { spanM: Math.round(spanM), zoom: z });
        return;
      }

      var maxBox = Math.round(spanM * 1.06);
      var mainByKind = { 6: [], 7: [], 3: [], 5: [], 4: [], 1: [], 2: [], 8: [] };
      var stubByKind = { 3: [], 5: [], 4: [], 1: [], 2: [], 8: [] };
      var rawLineByKind = { 3: [], 5: [], 4: [], 1: [], 2: [], 8: [] };

      for (var k = 0; k < rawPolys.length; k++) {
        var rp = rawPolys[k];
        if (rp.kind === 6 || rp.kind === 7) {
          var mPoly = [];
          for (var pq = 0; pq < rp.pts.length; pq++) {
            mPoly.push(latLonToMeters(rp.pts[pq].lat, rp.pts[pq].lon, lat, lon));
          }
          var clippedArea = clipPolygonToBox(mPoly, maxBox);
          if (clippedArea.length < 3) continue;

          var area2M = 0;
          var bestAreaD2 = 1e12;
          var sumAx = 0;
          var sumAy = 0;
          for (var ci = 0; ci < clippedArea.length; ci++) {
            var ca = clippedArea[ci];
            var cb2 = clippedArea[(ci + 1) % clippedArea.length];
            area2M += (ca.dx * cb2.dy - cb2.dx * ca.dy);
            var cd2 = ca.dx * ca.dx + ca.dy * ca.dy;
            if (cd2 < bestAreaD2) bestAreaD2 = cd2;
            sumAx += ca.dx;
            sumAy += ca.dy;
          }
          var areaM2 = Math.abs(area2M) / 2;
          if (rp.kind === 7 && areaM2 < 2500) continue;
          if (rp.kind === 6 && areaM2 < 600) continue;

          var simpPoly = douglasPeuckerMeters(clippedArea.concat([clippedArea[0]]), epsArea);
          if (simpPoly.length > 1) simpPoly.pop();
          if (simpPoly.length > 40) {
            simpPoly = douglasPeuckerMeters(simpPoly.concat([simpPoly[0]]), epsArea * 2);
            if (simpPoly.length > 1) simpPoly.pop();
          }
          if (simpPoly.length >= 3) {
            var areaQuad = classifyQuad(sumAx / clippedArea.length, sumAy / clippedArea.length,
                                        bestAreaD2, maxBox * 0.25);
            mainByKind[rp.kind].push({
              kind: rp.kind,
              pts: simpPoly,
              quad: areaQuad,
              score: bestAreaD2 / Math.max(1, Math.sqrt(areaM2 / 1000))
            });
          }
          continue;
        }

        if (rawLineByKind[rp.kind]) {
          var mPts = [];
          for (var lq = 0; lq < rp.pts.length; lq++) {
            mPts.push(latLonToMeters(rp.pts[lq].lat, rp.pts[lq].lon, lat, lon));
          }
          var pieces = clipPolylineToBox(mPts, maxBox);
          for (var pi = 0; pi < pieces.length; pi++) {
            rawLineByKind[rp.kind].push(pieces[pi]);
          }
        }
      }

      var lineKinds = [3, 5, 4, 1, 2, 8];
      for (var lki = 0; lki < lineKinds.length; lki++) {
        var lk = lineKinds[lki];
        var stitched = stitchMeterPolys(rawLineByKind[lk], snapM, 40);
        for (var si = 0; si < stitched.length; si++) {
          var simpLine = douglasPeuckerMeters(stitched[si], epsLine);
          if (simpLine.length < 2) continue;

          var lenM = 0;
          var bestD2 = 1e12;
          var sumLx = 0;
          var sumLy = 0;
          for (var vi = 0; vi < simpLine.length; vi++) {
            var v = simpLine[vi];
            var vd2 = v.dx * v.dx + v.dy * v.dy;
            if (vd2 < bestD2) bestD2 = vd2;
            sumLx += v.dx;
            sumLy += v.dy;
            if (vi > 0) {
              var pv = simpLine[vi - 1];
              lenM += Math.sqrt((v.dx - pv.dx) * (v.dx - pv.dx) + (v.dy - pv.dy) * (v.dy - pv.dy));
            }
          }
          var lQuad = classifyQuad(sumLx / simpLine.length, sumLy / simpLine.length,
                                   bestD2, maxBox * 0.22);
          var entry = {
            kind: lk,
            pts: simpLine,
            quad: lQuad,
            score: bestD2 / Math.max(30, Math.min(lenM, 350))
          };
          if (lenM >= minStubM) {
            mainByKind[lk].push(entry);
          } else {
            stubByKind[lk].push(entry);
          }
        }
      }

      var quotas = [
        { kind: 6, max: 12 }, // Filled water areas
        { kind: 7, max: 16 }, // Filled parks/greens
        { kind: 3, max: 10 }, // Waterway strokes
        { kind: 5, max: 12 }, // Tram / Luas
        { kind: 4, max: 12 }, // Rail / DART
        { kind: 1, max: 42 }, // Major streets
        { kind: 2, max: 52 }, // Minor streets
        { kind: 8, max: 16 }  // Pedestrian / service streets
      ];

      var selected = [];
      var usedVerts = 0;
      var leftoversByKind = {};

      function pickRoundRobin(bucketsByQuad, maxCount, capVerts) {
        var added = 0;
        var ptr = [0, 0, 0, 0, 0];
        var progressed = true;
        while (added < maxCount && selected.length < 155 && progressed) {
          progressed = false;
          for (var qIdx = 0; qIdx <= 4 && added < maxCount && selected.length < 155; qIdx++) {
            var qArr = bucketsByQuad[qIdx];
            while (ptr[qIdx] < qArr.length) {
              var cand = qArr[ptr[qIdx]++];
              var vc = Math.min(cand.pts.length, capVerts);
              if (usedVerts + vc <= 940) {
                selected.push(cand);
                usedVerts += vc;
                added++;
                progressed = true;
                break;
              }
            }
          }
        }
        return ptr;
      }

      function groupByQuad(items) {
        var q = [[], [], [], [], []];
        for (var idx = 0; idx < items.length; idx++) {
          q[items[idx].quad].push(items[idx]);
        }
        for (var j = 0; j < 5; j++) {
          q[j].sort(function (a, b) { return a.score - b.score; });
        }
        return q;
      }

      for (var qi = 0; qi < quotas.length && selected.length < 155; qi++) {
        var qSpec = quotas[qi];
        var kKind = qSpec.kind;
        var capV = (kKind === 6 || kKind === 7) ? 40 : 50;
        var mainQ = groupByQuad(mainByKind[kKind] || []);
        var mainPtr = pickRoundRobin(mainQ, qSpec.max, capV);

        var pickedCount = mainPtr[0] + mainPtr[1] + mainPtr[2] + mainPtr[3] + mainPtr[4];
        var remain = qSpec.max - pickedCount;
        if (remain > 0 && stubByKind[kKind] && stubByKind[kKind].length > 0 && selected.length < 155) {
          var stubQ = groupByQuad(stubByKind[kKind]);
          pickRoundRobin(stubQ, remain, capV);
        }

        if (kKind === 1 || kKind === 2 || kKind === 8) {
          var remQ = [[], [], [], [], []];
          for (var rq = 0; rq < 5; rq++) {
            for (var rpIdx = mainPtr[rq]; rpIdx < mainQ[rq].length; rpIdx++) {
              remQ[rq].push(mainQ[rq][rpIdx]);
            }
          }
          leftoversByKind[kKind] = remQ;
        }
      }

      // Quota spillover pass for spare budget in areas lacking trams/rail
      var spillOrder = [1, 2, 8];
      for (var sp = 0; sp < spillOrder.length && selected.length < 155 && usedVerts < 900; sp++) {
        var sk = spillOrder[sp];
        var lqObj = leftoversByKind[sk];
        if (lqObj) {
          pickRoundRobin(lqObj, 155 - selected.length, 50);
        }
      }

      var result = [];
      for (var ri2 = 0; ri2 < selected.length; ri2++) {
        var sItem = selected[ri2];
        var llPts = [];
        for (var pj = 0; pj < sItem.pts.length; pj++) {
          llPts.push({
            lat: lat + sItem.pts[pj].dy / 111200,
            lon: lon + sItem.pts[pj].dx / 66500
          });
        }
        result.push({ kind: sItem.kind, pts: llPts });
      }

      cb(null, result, { spanM: Math.round(spanM), zoom: z });
    }, false);
  }
}

module.exports = {
  latLonToMeters: latLonToMeters,
  packMapStopsBlob: packMapStopsBlob,
  packVehiclesBlob: packVehiclesBlob,
  packRoadsChunks: packRoadsChunks,
  packRoutePolyBlob: packRoutePolyBlob,
  sampleRouteByLegs: sampleRouteByLegs,
  decodePolyline: decodePolyline,
  douglasPeucker: douglasPeucker,
  decodeMvtTile: decodeMvtTile,
  fetchMapRoads: fetchMapRoads
};
