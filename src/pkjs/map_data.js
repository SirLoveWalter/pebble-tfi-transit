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
  var maxStops = Math.min(stops.length, 24);

  for (var i = 0; i < maxStops; i++) {
    var s = stops[i];
    var m = latLonToMeters(s.lat, s.lon, origLat, origLon);
    var nameBytes = encodeAsciiBytes(s.name, 19);
    var recLen = 8 + nameBytes.length;

    if (cur.length + recLen > 420 && count > 0) {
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

    if (cur.length + recLen > 420 && count > 0) {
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
  var totalVerts = 0;

  for (var i = 0; i < polylines.length && chunks.length < 4; i++) {
    var poly = polylines[i];
    if (!poly.pts || poly.pts.length < 2) continue;
    var pts = poly.pts;
    if (pts.length > 14) {
      pts = pts.slice(0, 14);
    }
    if (totalVerts + pts.length > 350) break;

    var byteLen = 2 + pts.length * 4;
    if (cur.length + byteLen > 420 && polyCount > 0) {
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
    totalVerts += pts.length;
  }

  if (polyCount > 0 || chunks.length === 0) {
    cur[0] = polyCount;
    chunks.push(cur);
  }
  return chunks;
}

function packRoutePolyBlob(pts, origLat, origLon) {
  var sampled = [];
  if (pts && pts.length > 0) {
    var step = Math.max(1, Math.ceil(pts.length / 78));
    for (var i = 0; i < pts.length; i += step) {
      sampled.push(pts[i]);
    }
    if (sampled[sampled.length - 1] !== pts[pts.length - 1] && sampled.length < 80) {
      sampled.push(pts[pts.length - 1]);
    }
  }
  var chunks = [];
  var cur = [0];
  var count = 0;
  for (var j = 0; j < sampled.length; j++) {
    if (cur.length + 4 > 420 && count > 0) {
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
// Pure-ES5 OpenFreeMap MVT (.pbf) Vector Tile Decoder (transportation + waterway)
// =========================================================================

var _tileTemplate = "https://tiles.openfreemap.org/planet/20261122_124456_pt/{z}/{x}/{y}.pbf";
var _tileTemplateFetchedAt = 0;
var _tileCache = {};
var _tileCacheKeys = [];
var _roadCache = {};
var _roadCacheKeys = [];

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

function classifyMvtFeature(layerName, tags) {
  if (layerName === "waterway") {
    var wc = tags["class"] || "";
    if (wc === "river" || wc === "canal" || wc === "stream") {
      return 3; // ROAD_WATER
    }
    return 0;
  }
  if (layerName === "water") {
    var wr = tags["class"] || "";
    if (wr === "river" || wr === "canal" || wr === "dock") {
      return 3; // ROAD_WATER
    }
    return 0;
  }
  if (layerName === "transportation") {
    var cls = tags["class"] || "";
    var sub = tags["subclass"] || "";
    if (sub === "tram" || sub === "light_rail" || cls === "transit") return 5; // ROAD_TRAM
    if (cls === "rail") return 4; // ROAD_RAIL
    if (cls === "motorway" || cls === "trunk" || cls === "primary" || cls === "secondary") {
      return 1; // ROAD_MAJOR
    }
    if (cls === "tertiary" || cls === "minor") return 2; // ROAD_MINOR
  }
  return 0;
}

function decodeMvtLayer(buf, start, end, z, xTile, yTile, outPolys) {
  // Pass 1: collect layer name, extent, keys, values, and raw feature slices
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

  if (name !== "transportation" && name !== "waterway" && name !== "water") {
    return;
  }

  // Pass 2: parse LineString features (and river Polygon rings in water layer)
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

    var allowPoly = (name === "water" && ftype === 3);
    if ((ftype !== 2 && !allowPoly) || !geomSlice || !tagSlice) continue;

    var tags = {};
    var tp = { pos: tagSlice[0] };
    while (tp.pos < tagSlice[1]) {
      var ki = readVarint(buf, tp);
      var vi = readVarint(buf, tp);
      if (ki < keys.length && vi < vals.length) {
        tags[keys[ki]] = vals[vi];
      }
    }

    var kind = classifyMvtFeature(name, tags);
    if (kind === 0) continue;

    // Decode MVT geometry command stream
    var gp = { pos: geomSlice[0] };
    var cx = 0;
    var cy = 0;
    var curPts = [];

    while (gp.pos < geomSlice[1]) {
      var cmdInt = readVarint(buf, gp);
      var cmdId = cmdInt & 7;
      var cmdCount = cmdInt >>> 3;
      if (cmdId === 1) { // MoveTo
        for (var m = 0; m < cmdCount && gp.pos < geomSlice[1]; m++) {
          if (curPts.length >= 2) {
            outPolys.push({ kind: kind, pts: curPts });
          }
          curPts = [];
          var dx1 = readVarint(buf, gp);
          var dy1 = readVarint(buf, gp);
          cx += (dx1 >>> 1) ^ -(dx1 & 1);
          cy += (dy1 >>> 1) ^ -(dy1 & 1);
          curPts.push(tileXYToLatLon(z, xTile, yTile, cx, cy, extent));
        }
      } else if (cmdId === 2) { // LineTo
        for (var l = 0; l < cmdCount && gp.pos < geomSlice[1]; l++) {
          var dx2 = readVarint(buf, gp);
          var dy2 = readVarint(buf, gp);
          cx += (dx2 >>> 1) ^ -(dx2 & 1);
          cy += (dy2 >>> 1) ^ -(dy2 & 1);
          curPts.push(tileXYToLatLon(z, xTile, yTile, cx, cy, extent));
        }
      } else if (cmdId === 7) { // ClosePath
        if (allowPoly && curPts.length >= 2) {
          curPts.push(curPts[0]);
        }
        if (curPts.length >= 2) {
          outPolys.push({ kind: kind, pts: curPts });
        }
        curPts = [];
      }
    }
    if (curPts.length >= 2) {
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

function getTileTemplate(cb) {
  var now = Date.now();
  if (_tileTemplateFetchedAt > 0 && (now - _tileTemplateFetchedAt) < 3600000) {
    cb(_tileTemplate);
    return;
  }
  var xhr = new XMLHttpRequest();
  xhr.open("GET", "https://tiles.openfreemap.org/planet", true);
  try { xhr.setRequestHeader("User-Agent", UA); } catch (e) {}
  xhr.timeout = 4000;
  xhr.onreadystatechange = function () {
    if (xhr.readyState !== 4) return;
    if (xhr.status >= 200 && xhr.status < 300) {
      try {
        var tj = JSON.parse(xhr.responseText);
        if (tj && Array.isArray(tj.tiles) && tj.tiles[0]) {
          _tileTemplate = tj.tiles[0];
          _tileTemplateFetchedAt = Date.now();
        }
      } catch (e) {}
    }
    cb(_tileTemplate);
  };
  xhr.ontimeout = function () { cb(_tileTemplate); };
  xhr.onerror = function () { cb(_tileTemplate); };
  xhr.send(null);
}

function fetchSingleMvtTile(tmpl, z, x, y, cb) {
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
        if (_tileCacheKeys.length > 12) {
          var old = _tileCacheKeys.shift();
          delete _tileCache[old];
        }
        cb(null, polys);
      } catch (err) {
        cb(err, []);
      }
    } else {
      cb(new Error("MVT HTTP " + xhr.status), []);
    }
  };
  xhr.ontimeout = function () { cb(new Error("MVT timeout"), []); };
  xhr.onerror = function () { cb(new Error("MVT network error"), []); };
  xhr.send(null);
}

function fetchMapRoads(lat, lon, radiusM, cb) {
  var r = Math.max(550, Math.min(2500, radiusM || 750));
  var cacheKey = Math.round(lat * 200) + "," + Math.round(lon * 200) + "," + Math.round(r / 400);
  var now = Date.now();
  if (_roadCache[cacheKey] && (now - _roadCache[cacheKey].ts) < 300000) {
    cb(null, _roadCache[cacheKey].polys);
    return;
  }

  var z = 14;
  var spanFactor = (r <= 1050) ? 0.35 : 0.65;
  var dlat = (r * spanFactor) / 111200;
  var dlon = (r * spanFactor) / 66500;
  var nw = latLonToTileXY(lat + dlat, lon - dlon, z);
  var se = latLonToTileXY(lat - dlat, lon + dlon, z);

  var tiles = [];
  for (var tx = nw.x; tx <= se.x && tiles.length < 4; tx++) {
    for (var ty = nw.y; ty <= se.y && tiles.length < 4; ty++) {
      tiles.push({ x: tx, y: ty });
    }
  }
  if (tiles.length === 0) {
    tiles.push(latLonToTileXY(lat, lon, z));
  }

  getTileTemplate(function (tmpl) {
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
          cb(new Error("Failed to fetch map tiles"), []);
          return;
        }

        // Filter to viewport, compute distance from center, and Douglas-Peucker simplify
        var maxBox = r * 1.15;
        var buckets = { 3: [], 1: [], 5: [], 4: [], 2: [] };
        for (var k = 0; k < rawPolys.length; k++) {
          var rp = rawPolys[k];
          var bestD2 = 1e12;
          var inside = false;
          for (var q = 0; q < rp.pts.length; q++) {
            var m = latLonToMeters(rp.pts[q].lat, rp.pts[q].lon, lat, lon);
            if (Math.abs(m.dx) <= maxBox && Math.abs(m.dy) <= maxBox) {
              inside = true;
            }
            var d2 = m.dx * m.dx + m.dy * m.dy;
            if (d2 < bestD2) bestD2 = d2;
          }
          if (!inside) continue;
          var simp = douglasPeucker(rp.pts, 18, lat, lon);
          if (simp.length >= 2) {
            var b = buckets[rp.kind] || buckets[2];
            b.push({ kind: rp.kind, pts: simp, dist2: bestD2 });
          }
        }

        // Sort each category closest-to-center first, then merge with balanced quotas
        var quotas = [
          { kind: 3, max: 10 }, // Water (Liffey / canals)
          { kind: 1, max: 28 }, // Major streets
          { kind: 5, max: 6 },  // Tram / Luas
          { kind: 4, max: 6 },  // Rail / DART
          { kind: 2, max: 14 }  // Minor streets
        ];
        var result = [];
        for (var qi = 0; qi < quotas.length; qi++) {
          var arr = buckets[quotas[qi].kind] || [];
          arr.sort(function (a, b) { return a.dist2 - b.dist2; });
          for (var ai = 0; ai < arr.length && ai < quotas[qi].max; ai++) {
            result.push({ kind: arr[ai].kind, pts: arr[ai].pts });
          }
        }
        if (result.length > 62) result = result.slice(0, 62);

        if (result.length > 0) {
          _roadCache[cacheKey] = { ts: now, polys: result };
          _roadCacheKeys.push(cacheKey);
          if (_roadCacheKeys.length > 10) {
            var old = _roadCacheKeys.shift();
            delete _roadCache[old];
          }
        }
        cb(null, result);
      });
    }
  });
}

module.exports = {
  latLonToMeters: latLonToMeters,
  packMapStopsBlob: packMapStopsBlob,
  packVehiclesBlob: packVehiclesBlob,
  packRoadsChunks: packRoadsChunks,
  packRoutePolyBlob: packRoutePolyBlob,
  decodePolyline: decodePolyline,
  douglasPeucker: douglasPeucker,
  decodeMvtTile: decodeMvtTile,
  fetchMapRoads: fetchMapRoads
};
