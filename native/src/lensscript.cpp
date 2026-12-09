#include "lensscript.h"

#include <QtMath>
#include "dnnmodel.h"

#include "lensmaterial.h"
#include "sceneaccess.h"

#include <QtEndian>
#include <QSize>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <duktape.h>

using namespace scene;

namespace {

// The Lens API as far as this host goes, written in JavaScript. `__lensRun`
// takes the scene description as JSON and returns the runs and writes as JSON.
// Objects from the scene are Proxies: a member outside the tables below
// throws "Unsupported API: ...", and every assignment is recorded.
const char prelude[] = R"JS(
(function (G) {
    'use strict';
    // The line number of such an error would point into this prelude, so it is left out.
    function unsupported(what) { var e = new Error('Unsupported API: ' + what); e.host = true; return e; }

    function makeVec(name, keys, aliases) {
        var n = keys.length;
        function V() {
            for (var i = 0; i < n; i++) this[keys[i]] = arguments.length > i ? +arguments[i] : 0;
        }
        aliases.forEach(function (alias, i) {
            Object.defineProperty(V.prototype, alias, {
                get: function () { return this[keys[i]]; },
                set: function (value) { this[keys[i]] = value; }
            });
        });
        function map(a, f) { var r = new V(); keys.forEach(function (k) { r[k] = f(a[k], k); }); return r; }
        V.prototype.add = function (o) { return map(this, function (v, k) { return v + o[k]; }); };
        V.prototype.sub = function (o) { return map(this, function (v, k) { return v - o[k]; }); };
        V.prototype.mult = function (o) { return map(this, function (v, k) { return v * o[k]; }); };
        V.prototype.div = function (o) { return map(this, function (v, k) { return v / o[k]; }); };
        V.prototype.scale = V.prototype.mult;
        V.prototype.multVec = V.prototype.mult;
        V.prototype.addVec = V.prototype.add;
        V.prototype.subVec = V.prototype.sub;
        V.prototype.divVec = V.prototype.div;
        V.prototype.uniformScale = function (s) { return map(this, function (v) { return v * s; }); };
        V.prototype.dot = function (o) { var self = this; return keys.reduce(function (s, k) { return s + self[k] * o[k]; }, 0); };
        V.prototype.distance = function (o) { return this.sub(o).length; };
        V.prototype.angleTo = function (o) {
            var l = this.length * o.length;
            return l > 0 ? Math.acos(Math.max(-1, Math.min(1, this.dot(o) / l))) : 0;
        };
        V.prototype.angleBetween = V.prototype.angleTo;
        V.prototype.reflect = function (normal) { return this.sub(normal.uniformScale(2 * this.dot(normal))); };
        V.prototype.project = function (o) { var l = o.dot(o); return l > 0 ? o.uniformScale(this.dot(o) / l) : new V(); };
        V.prototype.projectOnPlane = function (normal) { return this.sub(this.project(normal)); };
        V.prototype.clampLength = function (most) { var l = this.length; return l > most && l > 0 ? this.uniformScale(most / l) : this.uniformScale(1); };
        V.prototype.moveTowards = function (to, step) {
            var d = to.sub(this), l = d.length;
            return l <= step || l === 0 ? to.uniformScale(1) : this.add(d.uniformScale(step / l));
        };
        if (keys.length === 3)
            V.prototype.cross = function (o) { return new V(this.y * o.z - this.z * o.y, this.z * o.x - this.x * o.z, this.x * o.y - this.y * o.x); };
        V.prototype.normalize = function () { var l = this.length; return l > 0 ? this.uniformScale(1 / l) : new V(); };
        V.prototype.equal = function (o) { var self = this; return keys.every(function (k) { return self[k] === o[k]; }); };
        V.prototype.toString = function () { var self = this; return '{' + keys.map(function (k) { return k + ': ' + self[k]; }).join(', ') + '}'; };
        Object.defineProperty(V.prototype, 'lengthSquared', { get: function () { return this.dot(this); } });
        Object.defineProperty(V.prototype, 'length', { get: function () { return Math.sqrt(this.dot(this)); } });
        V.zero = function () { return new V(); };
        V.one = function () { return map(new V(), function () { return 1; }); };
        V.lerp = function (a, b, t) { return map(a, function (v, k) { return v + (b[k] - v) * t; }); };
        V.angleBetween = function (a, b) { return a.angleTo(b); };
        // Turning from one direction to the other at an even rate; the length goes straight
        // from one to the other. Directions too close to tell apart are mixed in a line.
        V.slerp = function (a, b, t) {
            var la = a.length, lb = b.length, angle = a.angleTo(b), s = Math.sin(angle);
            if (!(la > 0) || !(lb > 0) || s < 1e-6) return V.lerp(a, b, t);
            var wa = Math.sin((1 - t) * angle) / s / la, wb = Math.sin(t * angle) / s / lb, l = la + (lb - la) * t;
            return map(a, function (v, k) { return (v * wa + b[k] * wb) * l; });
        };
        V.prototype.__keys = keys;
        G[name] = V;
        return V;
    }
    var vec2 = makeVec('vec2', ['x', 'y'], ['r', 'g']);
    var vec3 = makeVec('vec3', ['x', 'y', 'z'], ['r', 'g', 'b']);
    var vec4 = makeVec('vec4', ['x', 'y', 'z', 'w'], ['r', 'g', 'b', 'a']);
    // The axes by name.
    [['forward', 0, 0, 1], ['back', 0, 0, -1], ['up', 0, 1, 0], ['down', 0, -1, 0], ['right', 1, 0, 0], ['left', -1, 0, 0]]
        .forEach(function (d) {
            vec3[d[0]] = function () { return new vec3(d[1], d[2], d[3]); };
            if (!d[3]) vec2[d[0]] = function () { return new vec2(d[1], d[2]); };
        });
    var vectors = { 2: vec2, 3: vec3, 4: vec4 };

    // Rotations. Pure arithmetic: nothing in the scene is turned by making one.
    function quat(w, x, y, z) { this.w = +w || 0; this.x = +x || 0; this.y = +y || 0; this.z = +z || 0; }
    quat.quatIdentity = function () { return new quat(1, 0, 0, 0); };
    quat.angleAxis = function (angle, axis) {
        var a = axis.normalize(), s = Math.sin(angle / 2);
        return new quat(Math.cos(angle / 2), a.x * s, a.y * s, a.z * s);
    };
    // Angles about x, y and z in radians, turned in the order y, x, z as the engine does.
    quat.fromEulerAngles = function (x, y, z) {
        var qx = quat.angleAxis(x, new vec3(1, 0, 0)), qy = quat.angleAxis(y, new vec3(0, 1, 0)), qz = quat.angleAxis(z, new vec3(0, 0, 1));
        return qy.multiply(qx).multiply(qz);
    };
    quat.fromEulerVec = function (v) { return quat.fromEulerAngles(v.x, v.y, v.z); };
    // The turn that takes one direction to another.
    quat.rotationFromTo = function (from, to) {
        var a = from.normalize(), b = to.normalize(), d = a.dot(b);
        if (d >= 1 - 1e-6) return quat.quatIdentity();
        if (d <= -1 + 1e-6) {
            var axis = Math.abs(a.x) < 0.9 ? new vec3(1, 0, 0).cross(a) : new vec3(0, 1, 0).cross(a);
            return quat.angleAxis(Math.PI, axis.normalize());
        }
        var c = a.cross(b), q = new quat(1 + d, c.x, c.y, c.z);
        q.normalize();
        return q;
    };
    // The rotation whose x, y and z axes are these (unit, square to each other, right-handed).
    function quatFromAxes(x, y, z) {
        var t = x.x + y.y + z.z, q;
        if (t > 0) { var s = Math.sqrt(t + 1) * 2; q = new quat(s / 4, (y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s); }
        else if (x.x > y.y && x.x > z.z) { var s1 = Math.sqrt(1 + x.x - y.y - z.z) * 2; q = new quat((y.z - z.y) / s1, s1 / 4, (y.x + x.y) / s1, (z.x + x.z) / s1); }
        else if (y.y > z.z) { var s2 = Math.sqrt(1 + y.y - x.x - z.z) * 2; q = new quat((z.x - x.z) / s2, (y.x + x.y) / s2, s2 / 4, (z.y + y.z) / s2); }
        else { var s3 = Math.sqrt(1 + z.z - x.x - y.y) * 2; q = new quat((x.y - y.x) / s3, (z.x + x.z) / s3, (z.y + y.z) / s3, s3 / 4); }
        q.normalize();
        return q;
    }
    // Facing along `forward` (the z axis) with y as near `up` as that allows.
    quat.lookAt = function (forward, up) {
        var z = forward.normalize(), y = up.sub(z.uniformScale(up.dot(z)));
        if (y.lengthSquared < 1e-8) y = (Math.abs(z.x) < 0.9 ? new vec3(1, 0, 0) : new vec3(0, 1, 0)), y = y.sub(z.uniformScale(y.dot(z)));
        y = y.normalize();
        return quatFromAxes(y.cross(z), y, z);
    };
    // The reverse: the angles about x, y and z that fromEulerAngles would turn into this rotation.
    quat.prototype.toEulerAngles = function () {
        var w = this.w, x = this.x, y = this.y, z = this.z;
        var m12 = 2 * (y * z - w * x), m02 = 2 * (x * z + w * y), m22 = 1 - 2 * (x * x + y * y), m10 = 2 * (x * y + w * z), m11 = 1 - 2 * (x * x + z * z);
        return new vec3(Math.asin(Math.max(-1, Math.min(1, -m12))), Math.atan2(m02, m22), Math.atan2(m10, m11));
    };
    // The older name, in degrees (the scripting reference's units for it).
    quat.prototype.toEuler = function () {
        var e = this.toEulerAngles(), k = 180 / Math.PI;
        return new vec3(e.x * k, e.y * k, e.z * k);
    };
    quat.slerp = function (a, b, t) {
        var d = a.dot(b), sign = d < 0 ? -1 : 1;
        d = Math.min(1, Math.abs(d));
        var angle = Math.acos(d), s = Math.sin(angle);
        var wa = s < 1e-6 ? 1 - t : Math.sin((1 - t) * angle) / s, wb = (s < 1e-6 ? t : Math.sin(t * angle) / s) * sign;
        return new quat(a.w * wa + b.w * wb, a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb);
    };
    quat.lerp = function (a, b, t) { return quat.slerp(a, b, t); };
    quat.prototype.multiply = function (o) {
        return new quat(this.w * o.w - this.x * o.x - this.y * o.y - this.z * o.z,
                        this.w * o.x + this.x * o.w + this.y * o.z - this.z * o.y,
                        this.w * o.y - this.x * o.z + this.y * o.w + this.z * o.x,
                        this.w * o.z + this.x * o.y - this.y * o.x + this.z * o.w);
    };
    quat.prototype.multiplyVec3 = function (v) {
        var p = this.multiply(new quat(0, v.x, v.y, v.z)).multiply(this.invert());
        return new vec3(p.x, p.y, p.z);
    };
    quat.prototype.mult = quat.prototype.multiply;
    quat.prototype.invert = function () {
        var n = this.dot(this) || 1;
        return new quat(this.w / n, -this.x / n, -this.y / n, -this.z / n);
    };
    quat.prototype.dot = function (o) { return this.w * o.w + this.x * o.x + this.y * o.y + this.z * o.z; };
    quat.prototype.normalize = function () {
        var l = Math.sqrt(this.dot(this));
        if (l > 0) { this.w /= l; this.x /= l; this.y /= l; this.z /= l; }
    };
    quat.prototype.getAngle = function () { return 2 * Math.acos(Math.max(-1, Math.min(1, this.w))); };
    quat.prototype.getAxis = function () {
        var s = Math.sqrt(Math.max(0, 1 - this.w * this.w));
        return s < 1e-6 ? new vec3(1, 0, 0) : new vec3(this.x / s, this.y / s, this.z / s);
    };
    quat.prototype.equal = function (o) { return this.w === o.w && this.x === o.x && this.y === o.y && this.z === o.z; };
    quat.prototype.toString = function () { return '{w: ' + this.w + ', x: ' + this.x + ', y: ' + this.y + ', z: ' + this.z + '}'; };
    quat.prototype.__keys = ['w', 'x', 'y', 'z'];
    // The turn from one rotation to another, as an angle. A rotation and its opposite are
    // the same turn, so the dot product is taken without its sign (a camera gyro template).
    quat.angleBetween = function (a, b) {
        var d = Math.abs(a.dot(b)), la = Math.sqrt(a.dot(a)) || 1, lb = Math.sqrt(b.dot(b)) || 1;
        return 2 * Math.acos(Math.max(-1, Math.min(1, d / (la * lb))));
    };
    G.quat = quat;

    // A column-major 3x3 matrix, as Lens Studio's mat3.
    function mat3(values) {
        this.m = values && values.length === 9 ? values.slice() : [1, 0, 0, 0, 1, 0, 0, 0, 1];
    }
    mat3.identity = function () { return new mat3(); };
    mat3.zero = function () { return new mat3([0, 0, 0, 0, 0, 0, 0, 0, 0]); };
    mat3.clone = function (m) { return new mat3(m.m); };
    mat3.makeFromRotation = function (q) {
        var x = q.x, y = q.y, z = q.z, w = q.w;
        return new mat3([1 - 2 * (y * y + z * z), 2 * (x * y + w * z), 2 * (x * z - w * y),
                         2 * (x * y - w * z), 1 - 2 * (x * x + z * z), 2 * (y * z + w * x),
                         2 * (x * z + w * y), 2 * (y * z - w * x), 1 - 2 * (x * x + y * y)]);
    };
    mat3.fromEulerAngles = function (e) { return mat3.makeFromRotation(quat.fromEulerAngles(e.x, e.y, e.z)); };
    mat3.multiply = function (a, b) {
        var r = new Array(9);
        for (var c = 0; c < 3; ++c)
            for (var row = 0; row < 3; ++row)
                r[c * 3 + row] = a.m[row] * b.m[c * 3] + a.m[3 + row] * b.m[c * 3 + 1] + a.m[6 + row] * b.m[c * 3 + 2];
        return new mat3(r);
    };
    mat3.prototype.multiply = function (other) { return mat3.multiply(this, other); };
    mat3.prototype.multiplyVec3 = function (v) {
        var m = this.m;
        return new vec3(m[0] * v.x + m[3] * v.y + m[6] * v.z, m[1] * v.x + m[4] * v.y + m[7] * v.z, m[2] * v.x + m[5] * v.y + m[8] * v.z);
    };
    mat3.prototype.transpose = function () { var m = this.m; return new mat3([m[0], m[3], m[6], m[1], m[4], m[7], m[2], m[5], m[8]]); };
    mat3.prototype.__keys = ['m'];
    // The columns and rows by name; a column can be assigned, as a template builds a basis
    // from three directions (`m.column1 = yAxis`).
    ['column0', 'column1', 'column2'].forEach(function (name, c) {
        Object.defineProperty(mat3.prototype, name, {
            get: function () { var m = this.m; return new vec3(m[c * 3], m[c * 3 + 1], m[c * 3 + 2]); },
            set: function (v) { this.m[c * 3] = v.x; this.m[c * 3 + 1] = v.y; this.m[c * 3 + 2] = v.z; }
        });
    });
    ['row0', 'row1', 'row2'].forEach(function (name, r) {
        Object.defineProperty(mat3.prototype, name, {
            get: function () { var m = this.m; return new vec3(m[r], m[3 + r], m[6 + r]); }
        });
    });
    G.mat3 = mat3;

    // A column-major 4x4 matrix, as Lens Studio's mat4. The template libraries bring
    // their own copy; this is the global one for scripts that call it directly.
    function mat4(values) {
        this.m = values && values.length === 16 ? values.slice() : [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];
    }
    mat4.identity = function () { return new mat4(); };
    mat4.zero = function () { return new mat4([0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]); };
    mat4.clone = function (m) { return new mat4(m.m); };
    mat4.multiply = function (a, b) {
        var r = new Array(16);
        for (var c = 0; c < 4; ++c)
            for (var row = 0; row < 4; ++row)
                r[c * 4 + row] = a.m[row] * b.m[c * 4] + a.m[4 + row] * b.m[c * 4 + 1] +
                                  a.m[8 + row] * b.m[c * 4 + 2] + a.m[12 + row] * b.m[c * 4 + 3];
        return new mat4(r);
    };
    mat4.perspective = function (fovY, aspect, near, far) {
        var f = 1 / Math.tan(fovY * Math.PI / 360), out = mat4.zero().m;
        out[0] = f / aspect; out[5] = f; out[10] = (far + near) / (near - far); out[11] = -1;
        out[14] = 2 * far * near / (near - far);
        return new mat4(out);
    };
    mat4.orthographic = function (left, right, bottom, top, near, far) {
        var out = mat4.identity().m;
        out[0] = 2 / (right - left); out[5] = 2 / (top - bottom); out[10] = -2 / (far - near);
        out[12] = -(right + left) / (right - left); out[13] = -(top + bottom) / (top - bottom);
        out[14] = -(far + near) / (far - near);
        return new mat4(out);
    };
    mat4.fromTranslation = function (v) { var m = mat4.identity(); m.m[12] = v.x; m.m[13] = v.y; m.m[14] = v.z; return m; };
    mat4.fromScale = function (v) { var m = mat4.identity(); m.m[0] = v.x; m.m[5] = v.y; m.m[10] = v.z; return m; };
    mat4.fromRotation = function (q) {
        var x = q.x, y = q.y, z = q.z, w = q.w, m = mat4.identity().m;
        m[0] = 1 - 2 * (y * y + z * z); m[1] = 2 * (x * y + w * z); m[2] = 2 * (x * z - w * y);
        m[4] = 2 * (x * y - w * z); m[5] = 1 - 2 * (x * x + z * z); m[6] = 2 * (y * z + w * x);
        m[8] = 2 * (x * z + w * y); m[9] = 2 * (y * z - w * x); m[10] = 1 - 2 * (x * x + y * y);
        return new mat4(m);
    };
    mat4.fromEulerAngles = function (e) { return mat4.fromRotation(quat.fromEulerAngles(e.x, e.y, e.z)); };
    mat4.makeBasis = function (x, y, z) {
        return new mat4([x.x, x.y, x.z, 0, y.x, y.y, y.z, 0, z.x, z.y, z.z, 0, 0, 0, 0, 1]);
    };
    mat4.compose = function (translation, rotation, scale) {
        return mat4.multiply(mat4.multiply(mat4.fromTranslation(translation), mat4.fromRotation(rotation)), mat4.fromScale(scale));
    };
    mat4.prototype.multiplyVec4 = function (v) {
        var m = this.m, x = v.x, y = v.y, z = v.z, w = v.w !== undefined ? v.w : 1;
        return new vec4(m[0] * x + m[4] * y + m[8] * z + m[12] * w,
                        m[1] * x + m[5] * y + m[9] * z + m[13] * w,
                        m[2] * x + m[6] * y + m[10] * z + m[14] * w,
                        m[3] * x + m[7] * y + m[11] * z + m[15] * w);
    };
    mat4.prototype.multiplyVec3 = function (v) { var r = this.multiplyVec4(new vec4(v.x, v.y, v.z, 0)); return new vec3(r.x, r.y, r.z); };
    mat4.prototype.multiplyDirection = mat4.prototype.multiplyVec3;
    mat4.prototype.multiplyPoint = function (v) { var r = this.multiplyVec4(new vec4(v.x, v.y, v.z, 1)); return new vec3(r.x, r.y, r.z); };
    mat4.prototype.multiply = function (other) { return mat4.multiply(this, other); };
    mat4.prototype.mult = mat4.prototype.multiply;
    mat4.prototype.mul = mat4.prototype.multiply;
    mat4.prototype.clone = function () { return new mat4(this.m); };
    mat4.prototype.transpose = function () {
        var m = this.m;
        return new mat4([m[0], m[4], m[8], m[12], m[1], m[5], m[9], m[13], m[2], m[6], m[10], m[14], m[3], m[7], m[11], m[15]]);
    };
    mat4.prototype.inverse = function () {
        var m = this.m, inv = new Array(16);
        inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
        inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
        inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
        inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
        inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
        inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
        inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
        inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
        inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
        inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
        inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
        inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
        inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
        inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
        inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
        inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
        var det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
        if (!det) return mat4.identity();
        for (var i = 0; i < 16; ++i) inv[i] /= det;
        return new mat4(inv);
    };
    mat4.prototype.toString = function () { return 'mat4(' + this.m.join(', ') + ')'; };
    mat4.prototype.__keys = ['m'];
    // The columns and rows by name, as a template reads a matrix it was handed
    // (`getWorldTransform().column0.x`). Columns are the four numbers as stored.
    ['column0', 'column1', 'column2', 'column3'].forEach(function (name, c) {
        Object.defineProperty(mat4.prototype, name, {
            get: function () { var m = this.m; return new vec4(m[c * 4], m[c * 4 + 1], m[c * 4 + 2], m[c * 4 + 3]); }
        });
    });
    ['row0', 'row1', 'row2', 'row3'].forEach(function (name, r) {
        Object.defineProperty(mat4.prototype, name, {
            get: function () { var m = this.m; return new vec4(m[r], m[4 + r], m[8 + r], m[12 + r]); }
        });
    });
    G.mat4 = mat4;

    var D, writes, proxies, passes, state, apis;

    function toPlain(value) {
        // A plain array (a region's point indices, a list of layers) travels as a list.
        if (Array.isArray(value)) return value.map(toPlain);
        // matrices go to a material as their flat column-major numbers
        if (value instanceof mat4 || value instanceof mat3) return value.m;
        if (value && value.__keys) return value.__keys.map(function (k) { return value[k]; });
        if (value && typeof value === 'object' && value.__uid) return { ref: value.__uid };
        // A ScreenTransform's rect: four edges, which the scene stores as fields.
        if (value && typeof value.left === 'number' && typeof value.right === 'number' &&
            typeof value.bottom === 'number' && typeof value.top === 'number')
            return { left: value.left, right: value.right, bottom: value.bottom, top: value.top };
        if (value === null || typeof value === 'number' || typeof value === 'boolean' || typeof value === 'string') return value;
        return { unsupported: typeof value };
    }
    function fromPlain(value) {
        if (Array.isArray(value)) {
            var V = vectors[value.length];
            if (!V) return value.slice();
            var v = new V();
            V.prototype.__keys.forEach(function (k, i) { v[k] = value[i]; });
            return v;
        }
        if (value && typeof value === 'object' && value.ref !== undefined) return thing(value.ref);
        return value;
    }
    function record(kind, target, type, name, value, material) {
        writes.push({ kind: kind, target: target, type: type, name: name, value: toPlain(value), material: material || '' });
    }

    // The main pass of a material. Writes made through a component and through
    // the material asset land on the same pass, as they do in the engine
    // unless the material was cloned (clone is not provided).
    function passProxy(componentUid, materialUid) {
        var material = D.materials[materialUid];
        if (!material) throw unsupported('main pass of a visual without a material');
        var values = passes[materialUid] || (passes[materialUid] = {});
        return new Proxy({}, {
            get: function (target, name) {
                if (typeof name !== 'string') return undefined;
                if (name in values) return values[name];
                if (name in material.props) return (values[name] = fromPlain(material.props[name]));
                // A pass of a material a script cloned: the copy is this pass.
                if (name === 'deepClone') return function () { return passProxy(componentUid, materialUid); };
                // A pass has the properties its material gives it: one it lacks reads as
                // undefined, which scripts test for (the tween library does) before using it.
                return undefined;
            },
            set: function (target, name, value) {
                values[name] = value;
                if (componentUid) record('componentPass', componentUid, D.things[componentUid].type, name, value, materialUid);
                else record('materialPass', materialUid, 'Asset.Material', name, value, materialUid);
                return true;
            }
        });
    }

    // A scene object's place. Reads start from the scene's stored values; a
    // script's own writes are kept and recorded for the renderer, which moves
    // the object. What tracking or a playing animation does to an object is
    // not known here, so anything asked in world terms at or below such an
    // object is refused instead of answered from the rest pose.
    var places = {}, transforms = {}, created = 0, trackedPlaces = {};
    // The faces tracking found in the last frame, each a flat list of its points' x and y from 0 to 1
    // (y from the top); null until the renderer has said, which it does before the second frame.
    var trackedFaces = null;
    // What a script may add to an object: components that need nothing from the renderer,
    // and a camera or a post effect, which the renderer is told of (kind "create").
    var creatable = ['Component.ScriptComponent', 'Component.AudioComponent', 'Component.TouchComponent', 'Component.InteractionComponent',
                     'Component.DeviceTracking', 'Component.Camera', 'Component.PostEffectVisual', 'Component.HintsComponent',
                     'Component.Head', 'Component.ScreenTransform', 'Component.Image', 'Component.SpriteVisual',
                     'Component.MeshVisual', 'Component.RenderMeshVisual', 'Component.AudioChainComponent',
                     'Component.RectangleSetter', 'Component.MLComponent', 'Component.ScreenRegionComponent'];
    // Each script component's own `script` object: what a script puts on it, other scripts read from the component.
    var scriptObjects = {};
    // The model components scripts built, by component: their inputs and outputs by name.
    var builtModels = {};
    // Calls a script is owed later (an answer that the original gives after the script has returned): made before the next frame's update.
    var deferred = [];
    function later(action) {
        var run = current;
        deferred.push(function () { if (run && !run.error) attempt(run, action); });
    }
    // A camera's colour attachments: what it draws into and how each starts. A script changes
    // one in place or assigns the whole list; either way the list is recorded whole.
    var attachmentLists = {};
    function recordAttachments(uid) {
        writes.push({ kind: 'property', target: uid, type: 'Component.Camera', name: 'colorRenderTargets', material: '',
                      value: attachmentLists[uid].map(function (a) {
                          var c = a.clearColor ? toPlain(a.clearColor) : [0, 0, 0, 0];
                          return { target: a.targetTexture && a.targetTexture.__uid ? a.targetTexture.__uid : '',
                                   option: +a.clearColorOption || 0, color: Array.isArray(c) ? c : [0, 0, 0, 0] };
                      }) });
    }
    function attachment(values) {
        var held = { owner: null };
        var proxy = new Proxy(values, {
            get: function (target, name) { return name === '__held' ? held : target[name]; },
            set: function (target, name, value) {
                target[name] = value;
                if (held.owner) recordAttachments(held.owner);
                return true;
            }
        });
        return proxy;
    }
    function attachmentsOf(uid, info) {
        if (attachmentLists[uid]) return attachmentLists[uid];
        // A camera always has its first attachment, however the scene stores its target.
        var list = (info.attachments && info.attachments.length ? info.attachments : [{ target: '', option: 0, color: [0, 0, 0, 0] }]).map(function (a) {
            var made = attachment({ targetTexture: thing(a.target || null), inputTexture: null, maskTexture: null,
                                    clearColorOption: a.option || 0, clearColor: fromPlain(a.color && a.color.length === 4 ? a.color : [0, 0, 0, 0]) });
            made.__held.owner = uid;
            return made;
        });
        return (attachmentLists[uid] = list);
    }
    // A set of render layers: a mask as a number, one bit a layer. The masks are wider than the 32 bits
    // JavaScript's own bit operators keep, so the bits are walked.
    function layerSet(mask) {
        var combine = function (other, keep) {
            var a = mask, b = layerNumber(other), out = 0;
            for (var bit = 1; a >= 1 || b >= 1; bit *= 2, a = Math.floor(a / 2), b = Math.floor(b / 2))
                if (keep(a % 2 >= 1, b % 2 >= 1)) out += bit;
            return layerSet(out);
        };
        return { __layers: mask,
                 union: function (other) { return combine(other, function (a, b) { return a || b; }); },
                 intersect: function (other) { return combine(other, function (a, b) { return a && b; }); },
                 except: function (other) { return combine(other, function (a, b) { return a && !b; }); },
                 contains: function (other) { return combine(other, function (a, b) { return b && !a; }).__layers === 0; },
                 isEmpty: function () { return mask === 0; },
                 toString: function () { return 'LayerSet(' + mask + ')'; } };
    }
    function layerNumber(value) { return value && value.__layers !== undefined ? value.__layers : +value || 0; }
    function placeOf(uid) {
        if (places[uid]) return places[uid];
        var info = D.things[uid] || {}, p = info.position || [0, 0, 0], r = info.rotation || [0, 0, 0, 1], s = info.scale || [1, 1, 1];
        return (places[uid] = { p: new vec3(p[0], p[1], p[2]), r: new quat(r[3], r[0], r[1], r[2]), s: new vec3(s[0], s[1], s[2]) });
    }
    function worldOf(uid, what, below) {
        var info = D.things[uid];
        if (!info) return { p: new vec3(), r: quat.quatIdentity(), s: vec3.one() };
        // A tracked head: where tracking last put it, or, before any face was seen, where the scene has it.
        var seen = trackedPlaces[uid];
        if (seen) return { p: seen.p, r: seen.r, s: placeOf(uid).s };
        // An object that only turns to face something (LookAt) is still where its parent puts it:
        // its own position can be answered, its turn and anything below it cannot.
        var looks = info.placer === 'Component.LookAtComponent';
        // Tracking or an animation places an object at run time. The scene's rest pose
        // is the only place known before the first frame; scripts that ask anyway get
        // that rather than an exception that would end the whole script.
        var own = placeOf(uid), at;
        if (!info.parent) at = { p: own.p, r: own.r, s: own.s };
        else {
            var up = worldOf(info.parent, what, true);
            at = { p: up.p.add(up.r.multiplyVec3(up.s.mult(own.p))), r: up.r.multiply(own.r), s: up.s.mult(own.s) };
        }
        return looks ? lookTurned(uid, info, at, what) : at;
    }
    // A LookAt's settings as they stand: the scene's, or what a script has set since.
    function lookSetting(look, name) {
        var set = state[look] && state[look][name];
        return set !== undefined ? set : (D.things[look] || {})[name];
    }
    // An object with a LookAt: where its parent puts it, turned as the LookAt asks (lookat.h is the renderer's copy of this).
    function lookTurned(uid, info, at, what) {
        var look = info.look, target = lookSetting(look, 'target');
        var targetUid = target && target.__uid !== undefined ? target.__uid : target;
        if (!targetUid || !D.things[targetUid]) return at;
        if (targetUid === uid) throw unsupported('Transform.' + what + ' of an object whose LookAt looks at itself');
        var to = worldOf(targetUid, what, true);
        var choice = (+lookSetting(look, 'aimVectors') || 6) - 1, upChoice = (+lookSetting(look, 'worldUpVector') || 2) - 1;
        if (choice < 0 || choice > 11) choice = 5;
        if (upChoice < 0 || upChoice > 8) upChoice = 1;
        var a = [0, 0, 1, 1, 2, 2][choice % 6], b = [1, 2, 0, 2, 0, 1][choice % 6], c = 3 - a - b;
        var unit = function (i) { return new vec3(i === 0 ? 1 : 0, i === 1 ? 1 : 0, i === 2 ? 1 : 0); };
        var toward = +lookSetting(look, 'lookAtMode') === 2 ? to.r.multiplyVec3(unit(2)) : to.p.sub(at.p);
        if (toward.lengthSquared < 1e-12) return at;
        toward = toward.normalize();
        if (choice >= 6) toward = toward.uniformScale(-1);
        var upward = upChoice < 3 ? unit(upChoice) : upChoice < 6 ? to.r.multiplyVec3(unit(upChoice - 3)) : at.r.multiplyVec3(unit(upChoice - 6));
        upward = upward.sub(toward.uniformScale(upward.dot(toward)));
        if (upward.lengthSquared < 1e-8) {
            var other = Math.abs(toward.x) < 0.9 ? unit(0) : unit(1);
            upward = other.sub(toward.uniformScale(other.dot(toward)));
        }
        upward = upward.normalize();
        var axes = [];
        axes[a] = toward; axes[b] = upward;
        axes[c] = b === (a + 1) % 3 ? toward.cross(upward) : upward.cross(toward);
        var offset = lookSetting(look, 'offsetRotation');
        var turn = quatFromAxes(axes[0], axes[1], axes[2]);
        if (offset && offset.w !== undefined) turn = turn.multiply(offset);
        return { p: at.p, r: turn, s: at.s };
    }
    function copyVec(v) { return new vec3(v.x, v.y, v.z); }
    function copyQuat(q) { return new quat(q.w, q.x, q.y, q.z); }
    function transformOf(uid) {
        if (transforms[uid]) return transforms[uid];
        var info = D.things[uid] || {};
        var parentWorld = function (what) {
            return info.parent ? worldOf(info.parent, what, true) : { p: new vec3(), r: quat.quatIdentity(), s: vec3.one() };
        };
        var set = function (name, value) { placeOf(uid)[name[0]] = value; record('transform', uid, 'SceneObject', name, value); };
        var direction = function (what, x, y, z) {
            return function () { return worldOf(uid, what).r.multiplyVec3(new vec3(x, y, z)); };
        };
        var known = {
            getSceneObject: function () { return thing(uid); },
            getLocalPosition: function () { return copyVec(placeOf(uid).p); },
            getLocalRotation: function () { return copyQuat(placeOf(uid).r); },
            getLocalScale: function () { return copyVec(placeOf(uid).s); },
            setLocalPosition: function (v) { set('position', copyVec(v)); },
            setLocalRotation: function (q) { set('rotation', copyQuat(q)); },
            setLocalScale: function (v) { set('scale', copyVec(v)); },
            getWorldPosition: function () { return copyVec(worldOf(uid, 'getWorldPosition').p); },
            getWorldTransform: function () { var at = worldOf(uid, 'getWorldTransform'); return mat4.compose(at.p, at.r, at.s); },
            getInvertedWorldTransform: function () { var at = worldOf(uid, 'getInvertedWorldTransform'); return mat4.compose(at.p, at.r, at.s).inverse(); },
            getWorldRotation: function () { return copyQuat(worldOf(uid, 'getWorldRotation').r); },
            getWorldScale: function () { return copyVec(worldOf(uid, 'getWorldScale').s); },
            setWorldPosition: function (v) {
                var up = parentWorld('setWorldPosition');
                set('position', up.r.invert().multiplyVec3(v.sub(up.p)).div(up.s));
            },
            setWorldRotation: function (q) { set('rotation', parentWorld('setWorldRotation').r.invert().multiply(q)); },
            setWorldScale: function (v) { set('scale', v.div(parentWorld('setWorldScale').s)); }
        };
        var directions = { forward: direction('forward', 0, 0, 1), back: direction('back', 0, 0, -1), up: direction('up', 0, 1, 0),
                           down: direction('down', 0, -1, 0), right: direction('right', 1, 0, 0), left: direction('left', -1, 0, 0) };
        return (transforms[uid] = new Proxy({}, {
            get: function (target, name) {
                if (known[name]) return known[name];
                if (directions[name]) return directions[name]();
                if (typeof name !== 'string') return undefined;
                throw unsupported('Transform.' + name);
            },
            set: function (target, name) { throw unsupported('Transform.' + String(name) + ' (assignment)'); }
        }));
    }

    // Animation clips as scripts drive them. A layer nothing has touched is left to the
    // renderer, which plays what the scene says. Once a script starts, stops, pauses or
    // weights a layer, its weight, whether it plays and where it stands are reported every
    // frame. Sounds apart, this is all an AnimationMixer does here.
    var mixers = {};
    function mixerOf(uid, info) {
        if (mixers[uid]) return mixers[uid];
        // The older mixer keeps no clip list (its clips sit on the objects' Animation
        // components, which this engine does not play). A script still asks for its
        // BaseLayer, so give one that exists and does nothing, instead of failing it.
        if (!(info.clips || []).length)
            info.clips = [{ name: 'BaseLayer', from: 0, to: 0, speed: 1, weight: 1, cycles: -1, disabled: true }];
        var layers = {}, order = [];
        (info.clips || []).forEach(function (clip) {
            var length = Math.max(0, clip.to - clip.from);
            var state = { name: clip.name || clip.layer, from: clip.from, to: clip.to, length: length, speed: clip.speed, weight: clip.weight,
                          cycles: clip.cycles === 0 ? -1 : clip.cycles, disabled: clip.disabled,
                          playing: !!info.autoplay && !clip.disabled, start: 0, held: 0, touched: false, callback: null, run: null };
            state.place = function () {
                if (!state.playing) return state.held;
                var along = (now - state.start) * state.speed;
                if (state.length <= 0) return 0;
                if (state.cycles > 0 && along >= state.cycles * state.length) return state.length;
                along %= state.length;
                return along < 0 ? along + state.length : along;
            };
            state.begin = function (offset, cycles, callback) {
                state.touched = true; state.playing = true; state.disabled = false;
                state.start = now - (+offset || 0) / (state.speed || 1);
                state.cycles = cycles === undefined || cycles === null || cycles <= 0 ? -1 : cycles;
                state.callback = typeof callback === 'function' ? callback : null; state.run = current;
            };
            state.halt = function (keep) { state.touched = true; state.held = keep ? state.place() : 0; state.playing = false; state.paused = !!keep; };
            state.goOn = function () {
                if (state.playing || !state.paused) return;
                state.touched = true; state.playing = true; state.paused = false; state.start = now - state.held / (state.speed || 1);
            };
            // Scripts name a clip by the name it carries in the editor and, for an older
            // template, by its layer. Both find the same state.
            layers[clip.name || clip.layer] = state;
            if (clip.layer && !layers[clip.layer]) layers[clip.layer] = state;
            state.face = new Proxy({}, {
                get: function (target, name) {
                    if (name === 'name') return state.name;
                    if (name === 'weight' || name === 'cycles' || name === 'from' || name === 'to' || name === 'disabled') return state[name];
                    if (name === 'speedRatio') return state.speed;
                    if (name === 'start') return function (offset, cycles) { state.begin(offset, cycles); };
                    if (name === 'startWithCallback') return function (offset, cycles, callback) { state.begin(offset, cycles, callback); };
                    if (name === 'stop') return function () { state.halt(false); };
                    if (name === 'pause') return function () { state.halt(true); };
                    if (name === 'resume') return function () { state.goOn(); };
                    if (name === 'isPlaying') return function () { return state.playing; };
                    if (name === 'getDuration') return function () { return state.length; };
                    if (name === 'getTime') return function () { return state.place(); };
                    if (typeof name !== 'string') return undefined;
                    throw unsupported('AnimationMixerLayer.' + name);
                },
                set: function (target, name, value) {
                    if (name === 'weight') state.weight = +value;
                    else if (name === 'speedRatio') { var at = state.place(); state.speed = +value; state.start = now - at / (state.speed || 1); }
                    else if (name === 'cycles') state.cycles = value <= 0 ? -1 : +value;
                    else if (name === 'disabled') state.disabled = !!value;
                    else throw unsupported('AnimationMixerLayer.' + String(name) + ' (assignment)');
                    state.touched = true;
                    return true;
                }
            });
            layers[clip.name || clip.layer] = state; order.push(state);
        });
        return (mixers[uid] = { layers: layers, order: order });
    }
    // Clips that have run their cycles stop and call back; every touched layer is reported.
    function settleMixers() {
        Object.keys(mixers).forEach(function (uid) {
            mixers[uid].order.forEach(function (state) {
                if (state.playing && state.cycles > 0 && state.length > 0 && (now - state.start) * state.speed >= state.cycles * state.length) {
                    state.playing = false; state.held = state.length; state.paused = false;
                    var callback = state.callback, run = state.run;
                    state.callback = null;
                    if (callback && run && !run.error) attempt(run, callback);
                }
                if (state.touched)
                    record('mixer', uid, 'Component.AnimationMixer', state.name, new vec3(state.weight, state.playing ? 1 : 0, state.place()));
            });
        });
    }

    function isVisual(type) { return /Visual$/.test(type) || type === 'Component.Image' || type === 'Component.Text'; }
    function typeMatches(wanted, type) {
        if (wanted === type) return true;
        // Older scripts name a type without "Component." in front.
        if (type === 'Component.' + wanted) return true;
        // A face patch has two names: older templates ask for FaceMaskVisual and the scene
        // stores the same component as FaceSubVisual (the TeamCelebrate face paints).
        if ((wanted === 'Component.FaceMaskVisual' && type === 'Component.FaceSubVisual') ||
            (wanted === 'Component.FaceSubVisual' && type === 'Component.FaceMaskVisual')) return true;
        if (wanted === 'Component.MeshVisual' && type === 'Component.RenderMeshVisual') return true;
        if (wanted === 'Component.RenderMeshVisual' && type === 'Component.MeshVisual') return true;
        if (wanted === 'Component.Script') return type === 'Component.ScriptComponent';
        return isVisual(type) && (wanted === 'Component.Visual' || wanted === 'Component.BaseMeshVisual' ||
            wanted === 'Component.MaterialMeshVisual');
    }

    // A deep copy of a scene object and everything below it, with new UIDs. The
    // copy exists for scripts; the renderer's scene is still the stored one.
    // A stored value in which the UIDs of a copied subtree are the copy's (a prefab script's inputs, for one).
    function withCopiedUids(value, uids) {
        if (typeof value === 'string') return Object.prototype.hasOwnProperty.call(uids, value) ? uids[value] : value;
        if (Array.isArray(value)) return value.map(function (item) { return withCopiedUids(item, uids); });
        if (value && typeof value === 'object') {
            var out = {};
            Object.keys(value).forEach(function (key) { out[key] = withCopiedUids(value[key], uids); });
            return out;
        }
        return value;
    }
    // Runs one script component; set when the Lens starts (see __lensStart).
    var startEntry = null;
    // `uids`, when given, takes the UID of each copy by the UID of what it copies.
    function cloneHierarchy(sourceUid, parentUid, uids) {
        var source = D.things[sourceUid];
        if (!source || source.kind !== 'object') return null;
        var made = 'created:' + (++created);
        if (uids) uids[sourceUid] = made;
        var copy = JSON.parse(JSON.stringify(source));
        copy.parent = parentUid || null;
        D.things[made] = copy;
        copy.components = (copy.components || []).map(function (old) {
            var component = D.things[old];
            if (!component) return old;
            var newUid = 'created:' + (++created);
            if (uids) uids[old] = newUid;
            var held = JSON.parse(JSON.stringify(component));
            held.object = made;
            D.things[newUid] = held;
            return newUid;
        });
        copy.children = (copy.children || []).map(function (child) { return cloneHierarchy(child, made, uids); }).filter(Boolean);
        if (!parentUid) D.roots.push(made);
        return made;
    }

    function members(uid, info) {
        var m = {
            name: function () { return info.name; },
            getTypeName: function () { return function () { return info.type; }; },
            isOfType: function () { return function (type) { return typeMatches(type, info.type); }; }
        };
        if (info.kind === 'component') {
            m.enabled = function () { return info.enabled; };
            m.setEnabled = function () { return function (value) { info.enabled = !!value; record('property', uid, info.type, 'enabled', !!value); }; };
            m.destroy = function () { return function () { info.enabled = false; record('property', uid, info.type, 'enabled', false); }; };
            m.getSceneObject = function () { return function () { return thing(info.object); }; };
            m.sceneObject = function () { return thing(info.object); };
            m.getTransform = function () { return function () { return transformOf(info.object); }; };
            if (isVisual(info.type)) {
                // Where it comes in its camera's drawing order: read from the scene, and followed when set.
                m.renderOrder = function () { return info.renderOrder || 0; };
                // The mesh a visual draws, when the scene names one (a face mesh's control
                // answers with its expression names; this engine's has none).
                m.mesh = function () { return info.mesh !== undefined ? thing(info.mesh) : null; };
                // A visual's mesh control, for templates that set a face index or weights
                // through the visual rather than through `mesh.control`.
                m.control = function () {
                    var mesh = info.mesh !== undefined ? thing(info.mesh) : null;
                    if (mesh && mesh.control) return mesh.control;
                    // A visual whose mesh is not stored still gets a control object, so a
                    // template that sets its face index continues; the renderer has no mesh.
                    var held = state[uid + ':control'];
                    if (!held)
                        held = state[uid + ':control'] = { faceIndex: 0, getExpressionNames: function () { return []; },
                                                          getExpressionWeights: function () { return []; },
                                                          getBlendShapeNames: function () { return []; } };
                    return held;
                };
                // Screens a mesh to the camera; accepted, the engine's screen quads are its own.
                m.snap = function () { return function () { return thing(uid); }; };
                m.setBlendShapeWeight = function () {
                    return function (name, value) {
                        var shapes = state[uid + ':shapes'] || (state[uid + ':shapes'] = {});
                        shapes[String(name)] = +value || 0;
                        record('property', uid, info.type, String(name), +value || 0);
                    };
                };
                if (info.stretchMode !== undefined)
                    m.stretchMode = function () { return info.stretchMode; };
                m.getRenderOrder = function () { return function () { return info.renderOrder || 0; }; };
                m.setRenderOrder = function () {
                    return function (order) { info.renderOrder = +order || 0; record('property', uid, info.type, 'renderOrder', info.renderOrder); };
                };
                m.mainPass = function () { return passProxy(uid, info.materials[0]); };
                m.mainMaterial = function () { return thing(info.materials[0]); };
                m.getMaterial = function () { return function (i) { return thing(info.materials[i]); }; };
                m.getMaterialsCount = function () { return function () { return info.materials.length; }; };
                // The whole list of materials, as the renderer is to have it.
                var recordMaterials = function () {
                    writes.push({ kind: 'property', target: uid, type: info.type, name: 'materials', value: info.materials.slice(), material: '' });
                };
                m.addMaterial = function () {
                    return function (material) {
                        if (!material || !material.__uid) throw unsupported('addMaterial of something that is not a material');
                        info.materials.push(material.__uid);
                        recordMaterials();
                    };
                };
                m.clearMaterials = function () { return function () { info.materials = []; recordMaterials(); }; };
            }
            if (info.type === 'Component.ScriptComponent') {
                m.api = function () {
                    var api = apis[uid] || (apis[uid] = {});
                    // A prefab whose script did not run still has the template's callback
                    // registration calls; they are accepted and never fire.
                    if (!api.addCallback) api.addCallback = function () {};
                    if (!api.removeCallback) api.removeCallback = function () {};
                    if (!api.addListener) api.addListener = function () {};
                    if (!api.removeListener) api.removeListener = function () {};
                    // A template calls this on a picker's script before that script has run.
                    if (!api.setSliderValue) api.setSliderValue = function () {};
                    return api;
                };
                // Events made on another script component (one a script created, usually) belong to the script that asks.
                m.createEvent = function () {
                    return function (type) {
                        if (!current) throw unsupported('createEvent outside a running script');
                        return makeEvent(type, current, uid);
                    };
                };
                m.removeEvent = function () {
                    return function (event) {
                        var at = events.indexOf(event);
                        if (at >= 0) events.splice(at, 1);
                        if (event) { event.enabled = false; event.callback = null; }
                    };
                };
            }
            if (info.type === 'Component.ScreenTransform') {
                // A screen rectangle as the scripts see it: anchors plus a scale, both writable.
                var st = state[uid + ':st'] || (state[uid + ':st'] = {
                    scale: new vec3(info.scale && info.scale.length === 3 ? info.scale : [1, 1, 1]),
                    rotation: info.rotation && info.rotation.length === 4 ? new quat(info.rotation[3], info.rotation[0], info.rotation[1], info.rotation[2]) : quat.quatIdentity(),
                    anchors: new Rect(info.anchors ? info.anchors.left : -1, info.anchors ? info.anchors.right : 1,
                                      info.anchors ? info.anchors.bottom : -1, info.anchors ? info.anchors.top : 1),
                    offsets: new Rect(info.offsets ? info.offsets.left : 0, info.offsets ? info.offsets.right : 0,
                                      info.offsets ? info.offsets.bottom : 0, info.offsets ? info.offsets.top : 0)
                });
                // A script moves an Image by moving its rect (a colour picker's knob follows
                // the touch this way). Changing the rect in place is what scripts do, so the
                // methods that change it record it; the scene is then read again with it.
                if (!st.anchors.__recorded) {
                    st.anchors.__recorded = true;
                    st.anchors.setCenter = function (point) {
                        Rect.prototype.setCenter.call(this, point);
                        record('property', uid, info.type, 'anchors', this);
                    };
                    st.anchors.setSize = function (size) {
                        Rect.prototype.setSize.call(this, size);
                        record('property', uid, info.type, 'anchors', this);
                    };
                }
                if (!st.offsets.__recorded) {
                    st.offsets.__recorded = true;
                    st.offsets.setCenter = function (point) {
                        Rect.prototype.setCenter.call(this, point);
                        record('property', uid, info.type, 'offsets', this);
                    };
                    st.offsets.setSize = function (size) {
                        Rect.prototype.setSize.call(this, size);
                        record('property', uid, info.type, 'offsets', this);
                    };
                }
                // Screen-space conversions. A ScreenTransform's local space is its anchors
                // rectangle, x and y from -1 to 1; the chain of ScreenTransforms above it
                // carries that rectangle to the screen's -1 to 1. The original client's
                // world point along the way is only used for its x and y, so the screen's
                // own coordinates stand in for it here.
                var screenTransformOf = function (objectUid) {
                    var object = D.things[objectUid];
                    if (!object) return null;
                    var components = object.components || [];
                    for (var i = 0; i < components.length; ++i) {
                        var component = D.things[components[i]];
                        if (component && component.type === 'Component.ScreenTransform') return component;
                    }
                    return null;
                };
                var anchorsRect = function (component) {
                    var held = state[component.uid + ':st'];
                    var a = held ? held.anchors : component.anchors;
                    if (!a) return { cx: 0, cy: 0, hw: 1, hh: 1 };
                    return { cx: (a.left + a.right) / 2, cy: (a.bottom + a.top) / 2,
                             hw: (a.right - a.left) / 2, hh: (a.top - a.bottom) / 2 };
                };
                // Offsets are in the world units of the orthographic camera above a
                // transform: its `size` is the screen's height.
                var offsetUnit = function (objectUid) {
                    var object = objectUid;
                    while (object) {
                        var holder = D.things[object];
                        if (!holder) break;
                        var components = holder.components || [];
                        for (var i = 0; i < components.length; ++i) {
                            var camera = D.things[components[i]];
                            if (camera && camera.type === 'Component.Camera' && camera.cameraType === 1 && camera.size > 0)
                                return { x: 2 / (camera.size * 16 / 9), y: 2 / camera.size };
                        }
                        object = holder.parent;
                    }
                    return { x: 0, y: 0 };
                };
                var transformsAboveOf = function (objectUid) {
                    var list = [], object = D.things[objectUid] ? D.things[objectUid].parent : null;
                    while (object) {
                        var above = screenTransformOf(object);
                        if (above) list.push(above);
                        object = D.things[object] ? D.things[object].parent : null;
                    }
                    return list;
                };
                // A transform's rectangle in its parent's -1..1, anchors and offsets together.
                // The screen half-span the parent's -1..1 covers is the product of the
                // transforms above it, so the offsets of each one are divided by it.
                var rectOfComponent = function (component) {
                    var r = anchorsRect(component);
                    var chain = transformsAboveOf(component.object).reverse(), w = 1, h = 1;
                    for (var i = 0; i < chain.length; ++i) {
                        var above = anchorsRect(chain[i]), o = chain[i].offsets;
                        if (o) {
                            var unit = offsetUnit(chain[i].object);
                            above.cx += (o.left + o.right) / 2 * unit.x / (w || 1);
                            above.cy += (o.bottom + o.top) / 2 * unit.y / (h || 1);
                            above.hw += (o.right - o.left) / 2 * unit.x / (w || 1);
                            above.hh += (o.top - o.bottom) / 2 * unit.y / (h || 1);
                        }
                        w *= above.hw;
                        h *= above.hh;
                    }
                    var o = component.offsets;
                    if (o) {
                        var unit = offsetUnit(component.object);
                        r.cx += (o.left + o.right) / 2 * unit.x / (w || 1);
                        r.cy += (o.bottom + o.top) / 2 * unit.y / (h || 1);
                        r.hw += (o.right - o.left) / 2 * unit.x / (w || 1);
                        r.hh += (o.top - o.bottom) / 2 * unit.y / (h || 1);
                    }
                    return r;
                };
                var rectOf = function () { return rectOfComponent(info); };
                var localToParent = function (point) {
                    var r = rectOf();
                    return new vec2(r.cx + point.x * r.hw, r.cy + point.y * r.hh);
                };
                var parentToLocal = function (point) {
                    var r = rectOf();
                    return new vec2(r.hw ? (point.x - r.cx) / r.hw : 0, r.hh ? (point.y - r.cy) / r.hh : 0);
                };
                var transformsAbove = function () { return transformsAboveOf(info.object); };
                var localToScreen = function (point) {
                    var at = localToParent(point), above = transformsAbove();
                    for (var i = 0; i < above.length; ++i) {
                        var r = rectOfComponent(above[i]);
                        at = new vec2(r.cx + at.x * r.hw, r.cy + at.y * r.hh);
                    }
                    return at;
                };
                var screenToParent = function (point) {
                    var above = transformsAbove().reverse(), at = point;
                    for (var i = 0; i < above.length; ++i) {
                        var r = rectOfComponent(above[i]);
                        at = new vec2(r.hw ? (at.x - r.cx) / r.hw : 0, r.hh ? (at.y - r.cy) / r.hh : 0);
                    }
                    return at;
                };
                // A screen point runs 0..1 from the top left corner, as a touch position does; the
                // rectangles above run -1..1 from the centre with y up.
                var toScreen = function (at) { return new vec2((at.x + 1) / 2, (1 - at.y) / 2); };
                var fromScreen = function (point) { return new vec2(point.x * 2 - 1, 1 - point.y * 2); };
                m.localPointToScreenPoint = function () { return function (point) { return toScreen(localToScreen(point)); }; };
                m.localPointToWorldPoint = function () { return function (point) { var at = localToScreen(point); return new vec3(at.x, at.y, 0); }; };
                m.screenPointToParentPoint = function () { return function (point) { return screenToParent(fromScreen(point)); }; };
                m.worldPointToParentPoint = function () { return function (point) { return screenToParent(new vec2(point.x, point.y)); }; };
                m.screenPointToLocalPoint = function () {
                    return function (point) {
                        var above = transformsAbove().reverse(), at = fromScreen(point);
                        for (var i = 0; i < above.length; ++i) {
                            var r = rectOfComponent(above[i]);
                            at = new vec2(r.hw ? (at.x - r.cx) / r.hw : 0, r.hh ? (at.y - r.cy) / r.hh : 0);
                        }
                        return parentToLocal(at);
                    };
                };
                m.worldPointToLocalPoint = function () {
                    return function (point) {
                        var above = transformsAbove().reverse(), at = new vec2(point.x, point.y);
                        for (var i = 0; i < above.length; ++i) {
                            var r = rectOfComponent(above[i]);
                            at = new vec2(r.hw ? (at.x - r.cx) / r.hw : 0, r.hh ? (at.y - r.cy) / r.hh : 0);
                        }
                        return parentToLocal(at);
                    };
                };
                m.scale = function () { return st.scale; };
                m.anchors = function () { return st.anchors; };
                m.offsets = function () { return st.offsets; };
                // The rectangle's centre in its parent's coordinates; a script that sets a
                // new one is recorded like the anchors it would move.
                m.position = function () { var r = rectOf(); return new vec2(r.cx, r.cy); };
                // A quaternion, as the scene stores it. The renderer does not turn rectangles by it yet.
                m.rotation = function () { return state[uid + ':rotation'] !== undefined ? state[uid + ':rotation'] : st.rotation; };
                m.isInScreenHierarchy = function () { return function () { return true; }; };
                m.containsScreenPoint = function () {
                    return function (point) {
                        var local = m.screenPointToLocalPoint()(point);
                        return local.x >= -1 && local.x <= 1 && local.y >= -1 && local.y <= 1;
                    };
                };
            }
            if (info.type === 'Component.SpriteVisual' && info.fillMode !== undefined) {
                // How the picture fills the sprite (0 fit, 1 fill, 2 stretch), as the scene stores it.
                m.fillMode = function () { return info.fillMode; };
            }
            if (info.type === 'Component.SpriteAligner') {
                m.size = function () { return state[uid + ':size'] || new vec2(1, 1); };
                m.bindingPoint = function () { return state[uid + ':binding'] || new vec2(0.5, 0.5); };
            }
            if (info.type === 'Component.Text') {
                // What the scene stores, until a script sets it. The colours and switches below are
                // objects a script changes in place, so what they hold is compared after every
                // script step (textStyles) and passed on when it differs.
                m.text = function () { return info.text !== undefined ? info.text : ''; };
                m.size = function () { return info.size !== undefined ? info.size : 48; };
                ['horizontalAlignment', 'verticalAlignment', 'horizontalOverflow', 'verticalOverflow', 'letterSpacing'].forEach(function (name) {
                    m[name] = function () { return info[name] !== undefined ? info[name] : 0; };
                });
                m.sizeToFit = function () { return !!info.sizeToFit; };
                var colourOf = function (stored, fallback) {
                    var c = stored && stored.length === 4 ? stored : fallback;
                    return new vec4(c[0], c[1], c[2], c[3]);
                };
                var textSettings = function (name) {
                    var held = state[uid + ':' + name];
                    if (held) return held;
                    var stored = (info.textStyle || {})[name] || {};
                    var fill = { color: colourOf(stored.color, [0, 0, 0, 1]), mode: 0, enabled: true };
                    var offset = stored.offset && stored.offset.length === 2 ? stored.offset : [0, 0];
                    held = state[uid + ':' + name] = {
                        enabled: stored.enabled !== undefined ? !!stored.enabled : false,
                        size: stored.size !== undefined ? stored.size : 0.05,
                        offset: new vec2(offset[0], offset[1]),
                        fill: fill, outline: fill, shadow: fill
                    };
                    textStyles[uid] = info;
                    textStylesSent[uid] = JSON.stringify(textStyleOf(uid)); // as the scene has it
                    return held;
                };
                m.outlineSettings = function () { return textSettings('outlineSettings'); };
                m.dropshadowSettings = function () { return textSettings('dropshadowSettings'); };
                m.backgroundSettings = function () { return textSettings('backgroundSettings'); };
                // A text's fill is a colour that a template also reaches through `.color`
                // (the countdown's setAlpha does `script.count.textFill.color.w = ...`).
                // The colour itself answers, with `color` pointing back at it.
                m.textFill = function () {
                    var fill = state[uid + ':textFill'];
                    if (!fill) {
                        fill = colourOf((info.textStyle || {}).fill, [1, 1, 1, 1]);
                        fill.color = fill;
                        state[uid + ':textFill'] = fill;
                        textStyles[uid] = info;
                        textStylesSent[uid] = JSON.stringify(textStyleOf(uid)); // as the scene has it
                    }
                    return fill;
                };
                m.rotation = function () { return state[uid + ':rotation'] !== undefined ? state[uid + ':rotation'] : quat.quatIdentity(); };
                m.textOutlineAlpha = function () { return state[uid + ':outlineAlpha'] !== undefined ? state[uid + ':outlineAlpha'] : 1; };
            }
            if (info.type === 'Component.LiquifyVisual') {
                // Until a script sets them, the scene's own values.
                m.radius = function () { return info.radius; };
                m.intensity = function () { return info.intensity; };
            }
            if (info.type === 'Component.FaceStretchVisual') {
                // Feature weights as the script sets them; one it has not set reads as the scene stores it.
                var stretch = state[uid + ':stretch'] || (state[uid + ':stretch'] = {});
                m.setFeatureWeight = function () {
                    return function (name, weight) { stretch[name] = +weight; record('stretch', uid, info.type, String(name), +weight); };
                };
                m.getFeatureWeight = function () {
                    return function (name) { return name in stretch ? stretch[name] : (info.features || {})[name] || 0; };
                };
                m.getFeatureNames = function () { return function () { return Object.keys(info.features || {}); }; };
            }
            if (info.type === 'Component.BlendShapes') {
                // The engine's meshes are not driven by a blendshape basis, so a script's
                // blendshape value is held and reported but changes no geometry.
                var shapes = state[uid + ':shapes'] || (state[uid + ':shapes'] = {});
                m.setBlendShape = function () {
                    return function (name, value) { shapes[String(name)] = +value || 0; record('property', uid, info.type, String(name), +value || 0); };
                };
                m.getBlendShape = function () { return function (name) { return shapes[String(name)] || 0; }; };
                m.getBlendShapeNames = function () { return function () { return Object.keys(shapes); }; };
            }
            if (info.type === 'Component.AnimationMixer') {
                var layerOf = function (name) {
                    var mixer = mixerOf(uid, info);
                    // An old mixer keeps a single unnamed clip while the script uses a name
                    // from its own template ("Layer0", "IDLE_1_29"): answer with that one.
                    return mixer.layers[name] || (mixer.order.length === 1 ? mixer.order[0] : null);
                };
                // Starting a clip the mixer does not have is an error. Stopping, pausing,
                // weighting or asking about one is not: a template stops its "None" sentinel
                // before it starts the first real clip (the ScanGround monster does), and the
                // original client lets that pass.
                var onLayer = function (action, missing) {
                    return function () {
                        return function (name, a, b, c) {
                            var state = layerOf(name);
                            if (!state) {
                                if (missing === 'throw') throw unsupported('an animation layer the mixer does not have: ' + name);
                                return missing === 'weight' ? 0 : undefined;
                            }
                            return action(state, a, b, c);
                        };
                    };
                };
                m.getLayer = function () { return function (name) { var state = layerOf(name); return state ? state.face : null; }; };
                m.getLayers = function () { return function () { return mixerOf(uid, info).order.map(function (state) { return state.face; }); }; };
                m.start = onLayer(function (state, offset, cycles) { state.begin(offset, cycles); }, 'throw');
                m.startWithCallback = onLayer(function (state, offset, cycles, callback) { state.begin(offset, cycles, callback); }, 'throw');
                m.stop = onLayer(function (state) { state.halt(false); }, 'ignore');
                m.pause = onLayer(function (state) { state.halt(true); }, 'ignore');
                m.resume = onLayer(function (state) { state.goOn(); }, 'ignore');
                m.setWeight = onLayer(function (state, weight) { state.weight = +weight; state.touched = true; }, 'ignore');
                m.getWeight = onLayer(function (state) { return state.weight; }, 'weight');
                // Where a layer's clip stands, in seconds from the clip's start.
                m.getLayerTime = onLayer(function (state) { return state.place(); }, 'weight');
                m.autoplay = function () { return !!info.autoplay; };
            }
            if (info.type === 'Component.LightSource') {
                // The layer a light draws on; the renderer's lights do not filter by it yet.
                m.renderLayer = function () { return layerSet(info.layers || 0); };
                m.setRenderLayer = function () {
                    return function (layer) { info.layers = layerNumber(layer); record('property', uid, info.type, 'renderLayer', info.layers); };
                };
                m.colorRenderLayer = function () { return layerSet(info.layers || 0); };
            }
            if (info.type === 'Component.Camera') {
                // As stored in the scene. A script's own changes are recorded and not followed by the renderer.
                m.type = function () { return info.cameraType || 0; };
                m.renderLayer = function () { return layerSet(info.layers || 0); };
                m.renderOrder = function () { return info.renderOrder || 0; };
                m.renderTarget = function () { return info.renderTarget ? thing(info.renderTarget) : null; };
                m.colorRenderTargets = function () { return attachmentsOf(uid, info); };
                m.supportedColorRenderTargetCount = function () { return 2; };
                m.isCameraInPortal = function () { return function () { return false; }; };
                m.project = function () {
                    return function (point) {
                        var at = worldOf(info.object, 'Camera.project');
                        var local = at.r.invert().multiplyVec3(point.sub(at.p));
                        var aspect = 1280 / 720;
                        var fov = (info.fov || 60) * Math.PI / 180;
                        var x, y;
                        if (info.cameraType === 1) {
                            var half = (info.size || 10) / 2;
                            x = local.x / (half * aspect); y = local.y / half;
                        } else {
                            var f = 1 / Math.tan(fov / 2), depth = -local.z;
                            if (depth <= 1e-6) return new vec2(0, 0);
                            x = local.x * f / (depth * aspect); y = local.y * f / depth;
                        }
                        return new vec3(x * 0.5 + 0.5, 0.5 - y * 0.5, 0);
                    };
                };
                m.worldSpaceToScreenSpace = m.project;
                m.screenSpaceToWorldSpace = function () {
                    // The depth is the second argument (a distance from the camera; 0 is the camera's own
                    // place), or the point's z where a script passes a vec3 alone.
                    return function (point, absoluteDepth) {
                        var at = worldOf(info.object, 'Camera.screenSpaceToWorldSpace');
                        var aspect = 1280 / 720, depth = -(typeof absoluteDepth === 'number' ? absoluteDepth : (point.z || 100));
                        var x, y;
                        if (info.cameraType === 1) {
                            var half = (info.size || 10) / 2;
                            x = (point.x * 2 - 1) * half * aspect; y = (1 - point.y * 2) * half;
                        } else {
                            var f = Math.tan((info.fov || 60) * Math.PI / 360);
                            x = (point.x * 2 - 1) * (-depth) * f * aspect; y = (1 - point.y * 2) * (-depth) * f;
                        }
                        return at.p.add(at.r.multiplyVec3(new vec3(x, y, depth)));
                    };
                };
                // The reverse of `project`: a point in the picture back into the world.
                m.unproject = m.screenSpaceToWorldSpace;
                ['fov', 'size', 'near', 'far'].forEach(function (name) {
                    if (info[name] !== undefined) m[name] = function () { return info[name]; };
                });
                // Scripts read and set the field of view in radians; the scene stores degrees.
                m.fov = function () { return (info.fov !== undefined ? info.fov : 60) * Math.PI / 180; };
                m.aspect = function () { return 1280 / 720; };
                m.devicePropertyUsage = function () { return info.deviceProperty !== undefined ? info.deviceProperty : 3; };
            }
            // Which face it belongs to, as the scene has it. A script's change is recorded and not followed.
            if (info.faceIndex !== undefined) m.faceIndex = function () { return info.faceIndex; };
            if (info.type === 'Component.Head') {
                // Faces in the picture: what tracking found in the last frame; before the renderer has
                // said, this head's own face once tracking has placed it.
                m.getFacesCount = function () {
                    return function () { return trackedFaces ? trackedFaces.length : trackedPlaces[info.object] ? 1 : 0; };
                };
                // One of its face's tracked points on the screen, x and y from 0 to 1 with y from the top.
                // The tracker has the first 75 of the original's 93; with no such face the answer is the corner.
                m.getLandmark = function () {
                    return function (index) {
                        index = +index;
                        if (!(index >= 0 && index < 75) || index !== Math.floor(index)) throw unsupported('Head.getLandmark of point ' + index);
                        var set = state[uid] && state[uid].faceIndex;
                        var face = trackedFaces && trackedFaces[set !== undefined ? +set : info.faceIndex || 0];
                        return face ? new vec2(face[index * 2], face[index * 2 + 1]) : new vec2(0, 0);
                    };
                };
                // The engine's head has no expression basis, so the request is accepted and nothing changes.
                m.setNeedsExpressionWeights = function () { return function () {}; };
                m.getExpressionWeightByName = function () {
                    return function (name) {
                        var set = state[uid] && state[uid].faceIndex;
                        var face = faceExpressions[set !== undefined ? +set : (info.faceIndex || 0)];
                        return face && face[name] !== undefined ? +face[name] : 0;
                    };
                };
                // The older names. `getPosition2d` is taken to answer as `getLandmark` does, and `getSize` with
                // the face's extent on a screen that runs from -1 to 1 (twice the extent in those 0-to-1 units):
                // the one template that uses them ("lipsFix": lip gap over half the size's y, under 0.03) then
                // makes the same test as its successor (lip gap over forehead to chin, under 0.03).
                m.getPosition2d = m.getLandmark;
                m.getSize = function () {
                    return function () {
                        var set = state[uid] && state[uid].faceIndex;
                        var face = trackedFaces && trackedFaces[set !== undefined ? +set : info.faceIndex || 0];
                        if (!face) return new vec2(0, 0);
                        var left = 1 / 0, right = -1 / 0, top = 1 / 0, bottom = -1 / 0;
                        for (var i = 0; i + 1 < face.length; i += 2) {
                            left = Math.min(left, face[i]); right = Math.max(right, face[i]);
                            top = Math.min(top, face[i + 1]); bottom = Math.max(bottom, face[i + 1]);
                        }
                        return new vec2(2 * (right - left), 2 * (bottom - top));
                    };
                };
                m.setAttachmentPointType = function () {
                    return function (type) { record('property', uid, info.type, 'attachmentPointType', +type || 0); };
                };
                // A point of the face's fitted model (Candide's 115 points, with the face's shape,
                // expression and pose), as the client's code has it: each pair is (point, weight), the
                // point's number is cut to a whole number, the weights are used as given, a number
                // outside the model or a face that is not tracked is an error. The answer is in the
                // camera's space, in centimetres.
                var facePoint = function (index) {
                    var place = trackedPlaces[info.object];
                    if (!place || !place.points) throw new Error('Head is not tracked!');
                    var count = place.points.length / 3;
                    index = index < 0 ? Math.ceil(index) : Math.floor(index);
                    if (!(index >= 0 && index < count)) throw new Error('index = ' + index + ' is out of range = ' + count + '!');
                    return new vec3(place.points[index * 3], place.points[index * 3 + 1], place.points[index * 3 + 2]);
                };
                m.getBarycentricPos = function () {
                    return function (pairs) {
                        var sum = new vec3(0, 0, 0);
                        for (var i = 0; pairs && i < pairs.length; i++) {
                            var point = facePoint(+pairs[i].x), weight = +pairs[i].y;
                            sum.x += point.x * weight; sum.y += point.y * weight; sum.z += point.z * weight;
                        }
                        return sum;
                    };
                };
                // With a number, that point of the model; without one, the head's own place.
                m.getPosition = function () {
                    return function (index) {
                        if (index !== undefined) return facePoint(+index);
                        var place = trackedPlaces[info.object];
                        return place ? copyVec(place.p) : new vec3(0, 0, 0);
                    };
                };
                m.getRotation = function () {
                    return function () {
                        var place = trackedPlaces[info.object];
                        return place ? copyQuat(place.r) : quat.quatIdentity();
                    };
                };
                m.getScale = function () { return function () { return new vec3(1, 1, 1); }; };
            }
            if (info.type === 'Component.HintsComponent') {
                // The app's window shows the caption; the id names it.
                m.showHint = function () {
                    return function (id, seconds) {
                        var hint = String(id === undefined || id === null ? '' : id);
                        if (hint) hints.push({ action: 'show', id: hint, seconds: +seconds || 0 });
                        return true;
                    };
                };
                m.hideHint = function () {
                    return function (id) {
                        hints.push({ action: 'hide', id: String(id === undefined || id === null ? '' : id), seconds: 0 });
                        return true;
                    };
                };
            }
            if (info.type === 'Component.DeviceTracking') {
                // A desktop camera does not turn: the device stands upright and still.
                m.requestDeviceTrackingMode = function () { return function () {}; };
                m.isDeviceTrackingModeSupported = function () { return function () { return false; }; };
                m.rotationOptions = function () { return {}; };
                m.surfaceOptions = function () { return {}; };
                m.worldTrackingCapabilities = function () { return { hasWorldMesh: false, hasSurfaceTracking: false }; };
                // A ray cast answers with a list of hits; there is no world mesh here, so
                // the list is empty (a null answer would crash a template that compares
                // the hit count with false: ScanGround's null != false is true).
                m.raycastWorldMesh = function () { return function () { return []; }; };
                m.raycastSurfaces = function () { return function () { return []; }; };
            }
            if (info.type === 'Component.LookAtComponent') {
                // Its settings by the scripting names. Setting one is followed by the renderer and by this host.
                m.aimVectors = function () { return info.aimVectors; };
                m.worldUpVector = function () { return info.worldUpVector; };
                m.lookAtMode = function () { return info.lookAtMode; };
                m.target = function () { return thing(info.target || null); };
                m.offsetRotation = function () { var o = info.offsetRotation || [0, 0, 0, 1]; return new quat(o[3], o[0], o[1], o[2]); };
            }
            if (info.type === 'Component.ObjectTracking' || info.type === 'Component.MarkerTrackingComponent' ||
                info.type === 'Component.WorldTracking' || info.type === 'Component.ObjectTracking3D') {
                // Tracking is not run here; the calls are accepted and the events never fire.
                m.onObjectFound = function () { return function () {}; };
                m.onObjectLost = function () { return function () {}; };
                m.onMarkerFound = function () { return function () {}; };
                m.onMarkerLost = function () { return function () {}; };
                m.registerDescriptorStart = function () { return function () {}; };
                m.registerDescriptorCancel = function () { return function () {}; };
                m.requestDeviceTrackingMode = function () { return function () {}; };
                m.isDeviceTrackingModeSupported = function () { return function () { return false; }; };
                m.rotationOptions = function () { return {}; };
                m.surfaceOptions = function () { return {}; };
                m.isTracking = function () { return function () { return false; }; };
                m.isAttachmentPointTracking = function () { return function () { return false; }; };
                m.marker = function () {
                    return { height: 1, width: 1, getAspectRatio: function () { return 1; } };
                };
            }
            if (info.type === 'Component.RectangleSetter') {
                m.setRect = function () { return function (rect) { state[uid + ':rect'] = rect; record('property', uid, info.type, 'rect', rect); }; };
                m.rect = function () { return state[uid + ':rect'] || null; };
            }
            if (info.type === 'Component.ScreenRegionComponent') {
                // The screen rectangle the original uses for capture and preview regions.
                m.getRect = function () { return function () { return state[uid + ':rect'] || new Rect(-1, 1, -1, 1); }; };
                m.region = function () { return state[uid + ':region'] !== undefined ? state[uid + ':region'] : 0; };
            }
            if (info.type === 'Component.Physics.BodyComponent' || info.type === 'Component.Physics.ColliderComponent' ||
                info.type === 'Physics.ColliderComponent') {
                // What a collider reports on. Physics is not run here; the filter is an object
                // a script writes its settings into, so asking for it cannot fail.
                m.overlapFilter = function () {
                    return state[uid + ':overlapFilter'] || (state[uid + ':overlapFilter'] = {
                        includeStatic: true, includeDynamic: true, includeIntangible: true,
                        includeDynamic3D: true, includeDynamic2D: true
                    });
                };
                m.onCollisionEnter = function () { return function () {}; };
                m.onCollisionStay = function () { return function () {}; };
                m.onCollisionExit = function () { return function () {}; };
                // Overlap events are handler objects a script adds to; no overlap happens here.
                ['onOverlapEnter', 'onOverlapStay', 'onOverlapExit'].forEach(function (name) {
                    m[name] = function () {
                        return state[uid + ':' + name] || (state[uid + ':' + name] = {
                            enabled: true, add: function () {}, remove: function () {}, clear: function () {}, trigger: function () {}
                        });
                    };
                });
            }
            if (info.type === 'Component.ManipulateComponent') {
                // Drag limits the scene sets. The engine has no pointer drag; the values
                // are answered so a script that reads them keeps running.
                ['minDistance', 'maxDistance'].forEach(function (name) {
                    m[name] = function () { return info[name] !== undefined ? info[name] : 0; };
                });
                m.enableManipulateType = function () { return function () {}; };
                m.isManipulateTypeEnabled = function () { return function () { return true; }; };
            }
            if (info.type === 'Component.HairVisual') {
                // The original client had the hardware for simulated hair, and scripts decide by this
                // whether to smooth the wig. That the wig is drawn here from its guides, unsimulated,
                // is the renderer's business: the scene's own setting is what scripts are told.
                m.isHardwareSupported = function () { return true; };
                m.fallbackModeEnabled = function () { return !!info.fallbackMode; };
            }
            if (info.type === 'Component.AudioComponent') {
                // The calls become actions the app plays on the machine's speakers, with the
                // track's member path and the component's volume and loop setting.
                var recordSound = function (action, argument) {
                    if (action === 'play') info.playing = true, info.paused = false;
                    else if (action === 'stop') info.playing = false, info.paused = false;
                    else if (action === 'pause') info.paused = true;
                    else if (action === 'resume') info.paused = false;
                    audio.push({ component: uid, path: info.path || '', action: action,
                                 volume: info.volume !== undefined ? +info.volume : 1,
                                 loop: !!info.loop || (action === 'play' && argument < 0) });
                };
                m.play = function () { return function (times) { recordSound('play', times); }; };
                m.stop = function () { return function () { recordSound('stop'); }; };
                m.pause = function () { return function () { recordSound('pause'); }; };
                m.resume = function () { return function () { recordSound('resume'); }; };
                m.setOnFinish = function () { return function (callback) { info.onFinish = callback; }; };
                m.isPlaying = function () { return function () { return !!info.playing; }; };
                m.isPaused = function () { return function () { return !!info.paused; }; };
                m.audioTrack = function () { return info.audioTrack ? thing(info.audioTrack) : null; };
                m.volume = function () { return info.volume !== undefined ? +info.volume : 1; };
                m.position = function () { return 0; };
                m.duration = function () { return 0; };
            }
            if (info.type === 'Component.TouchComponent' || info.type === 'Component.InteractionComponent') {
                // Taps are delivered to every tap callback wherever they land, so what a touch component covers does not matter here.
                var accepted = function () { return function () {}; };
                m.addMeshVisual = accepted; m.removeMeshVisual = accepted; m.addTouchBlockingException = accepted;
                m.enableTouchBlocking = accepted; m.disableTouchBlocking = accepted;
                // Nothing is ever held down here: a tap comes and goes within one call.
                m.isSelected = function () { return false; };
                m.isHovered = function () { return false; };
                m.isFocused = function () { return false; };
                // A gesture reaches these handlers through the host's tap and touch calls;
                // focus, hover and long press never happen here.
                ['onTap', 'onTouchStart', 'onTouchEnd', 'onTouchMove', 'onFocusStart', 'onFocusEnd',
                 'onHoverStart', 'onHoverEnd', 'onLongPress'].forEach(function (name) {
                    m[name] = function () { return handlerFor(uid, name); };
                });
            }
            if (info.type === 'Component.MLComponent') {
                // A model a script builds (`build` with the inputs and outputs it described) is run by the
                // renderer, which is told of it: the outputs asked for as textures become textures the
                // renderer fills, the numbers going in and coming out pass through `__lensModelInputs`
                // and `__lensModelOutputs` each frame, and `onLoadingFinished` is called before the next
                // frame. A model component stored in the scene is not built here and its callbacks never fire.
                m.onLoadingFinished = function () { return function () {}; };
                m.onLoadingFailed = function () { return function () {}; };
                m.load = function () { return function () {}; };
                m.build = function () {
                    return function (placeholders) {
                        var held = state[uid] || {}, modelUid = held.model && held.model.__uid ? held.model.__uid : '';
                        var known = modelUid && D.things[modelUid] && D.things[modelUid].outputs || {};
                        var ml = builtModels[uid] = { inputs: {}, outputs: {}, loaded: false };
                        var described = { model: modelUid, inputs: [], outputs: [] };
                        (Array.isArray(placeholders) ? placeholders : []).forEach(function (p) {
                            if (!p || typeof p.name !== 'string') return;
                            if (p.isInput) {
                                ml.inputs[p.name] = p;
                                described.inputs.push({ name: p.name, texture: p.texture && p.texture.__uid ? p.texture.__uid : '' });
                                return;
                            }
                            ml.outputs[p.name] = p;
                            var shape = known[p.name];
                            if (shape) {
                                p.shape = new vec3(shape[2], shape[1], shape[0]);
                                p.data = new Float32Array(shape[0] * shape[1] * shape[2]);
                            }
                            if (p.asTexture) {
                                var made = 'created:' + (++created);
                                D.things[made] = { kind: 'asset', type: 'Asset.Texture', name: p.name, width: shape ? shape[2] : 1, height: shape ? shape[1] : 1 };
                                record('create', made, 'Asset.Texture', p.name, null);
                                writes.push({ kind: 'property', target: made, type: 'Asset.Texture', name: 'control', material: '',
                                              value: { type: 'Provider.ModelOutputTextureProvider', component: uid, output: p.name } });
                                p.texture = thing(made);
                            }
                            described.outputs.push({ name: p.name, texture: p.texture && p.texture.__uid ? p.texture.__uid : '' });
                        });
                        writes.push({ kind: 'property', target: uid, type: info.type, name: 'build', material: '', value: described });
                        later(function () {
                            ml.loaded = true;
                            var done = state[uid] && state[uid].onLoadingFinished;
                            if (typeof done === 'function') done();
                        });
                    };
                };
                m.isLoaded = function () { return !!(builtModels[uid] && builtModels[uid].loaded); };
                m.state = function () { return builtModels[uid] ? (builtModels[uid].loaded ? 3 : 2) : 0; };
                m.runImmediate = function () { return function () {}; };
                m.stop = function () { return function () {}; };
                m.cancel = function () { return function () {}; };
                m.waitOnLoading = function () { return function () {}; };
                m.waitOnRunning = function () { return function () {}; };
                // The model the scene names, if any: a template only checks that one is set
                // before it describes its inputs, so a model asset stands for it here.
                m.model = function () { return state[uid + ':model'] || { name: info.name || 'model' }; };
                m.setModel = function () { return function (value) { state[uid + ':model'] = value; }; };
                // A scheduled run never happens, but a script that asks for one keeps its flow.
                m.runScheduled = function () { return function () {}; };
                m.frameTiming = function () { return state[uid + ':frameTiming'] || 0; };
                // An input or output carries a named value; only the call shape is answered.
                var ioOf = function (key, name) {
                    var held = state[uid + ':io:' + key] || (state[uid + ':io:' + key] = {
                        name: name, shape: new vec3(1, 1, 1), mode: 0, texture: null,
                        data: { set: function () {}, get: function () { return 0; } },
                        floatValue: 0, intValue: 0, boolValue: false
                    });
                    return held;
                };
                m.getInputs = function () { return function () { return [ioOf('in:0', '')]; }; };
                m.getOutputs = function () { return function () { return [ioOf('out:0', '')]; }; };
                m.getInput = function () {
                    return function (name) { var ml = builtModels[uid]; return ml && ml.inputs[name] ? ml.inputs[name] : ioOf('in:' + name, name); };
                };
                m.getOutput = function () {
                    return function (name) { var ml = builtModels[uid]; return ml && ml.outputs[name] ? ml.outputs[name] : ioOf('out:' + name, name); };
                };
                m.setInput = function () { return function () {}; };
            }
            if (info.type === 'Component.AudioChainComponent') {
                var silentCall = function () { return function () {}; };
                m.setParameter = silentCall; m.setInput = silentCall; m.setOutput = silentCall;
                m.play = silentCall; m.stop = silentCall;
                m.getParameter = function () { return function () { return 0; }; };
            }
            if (info.type === 'Component.VFXComponent') {
                m.asset = function () { return state[uid + ':asset'] || null; };
                m.setAsset = function () { return function (asset) { state[uid + ':asset'] = asset; record('property', uid, info.type, 'asset', asset); }; };
            }
            if (info.type === 'Component.ParticlesVisual') {
                // Particles are not drawn by this engine; the calls a script makes are accepted.
                var particlesCall = function () { return function () {}; };
                m.play = particlesCall; m.stop = particlesCall; m.pause = particlesCall;
                m.restart = particlesCall; m.clear = particlesCall; m.setEnabled = particlesCall;
                m.isPlaying = function () { return false; };
                m.getDuration = function () { return 0; };
            }
            if (info.type === 'Component.DataComponent') {
                // A data provider would fill the component from a service; there is none here,
                // and a script that finds no user data stops its own display.
                m.activateProvider = function () { return function () {}; };
                m.getData = function () { return function () { return null; }; };
            }
        } else if (info.kind === 'object') {
            var matching = function (type) {
                var list = info.components.filter(function (c) { return typeMatches(type, D.things[c].type); }).map(thing);
                // A prefab's stored subtree is not copied when it is instantiated, so a
                // script component the template expects there is given as an empty one:
                // its `api` exists, and the template reports the missing tracker instead
                // of the host ending the whole script.
                if (!list.length && info.prefab && typeMatches(type, 'Component.ScriptComponent')) {
                    var made = 'created:' + (++created);
                    D.things[made] = { kind: 'component', type: 'Component.ScriptComponent', name: '', object: uid, enabled: true, materials: [] };
                    info.components.push(made);
                    list.push(thing(made));
                }
                return list;
            };
            m.enabled = function () { return info.enabled; };
            m.layer = function () { return layerSet(info.layers || 0); };
            m.getTransform = function () { return function () { return transformOf(uid); }; };
            // A destroyed object is hidden: the scene's enabled flag is what the renderer follows.
            m.destroy = function () {
                return function () { info.enabled = false; record('property', uid, 'SceneObject', 'enabled', false); };
            };
            // The older trigger API: a per-object trigger that scripts replace with their own.
            m.trigger = function () {
                return state[uid + ':trigger'] || (state[uid + ':trigger'] = {
                    callback: undefined, active: false,
                    isActive: function () { return this.active; },
                    reset: function () { this.active = false; if (this.callback) { this.callback.enabled = false; this.callback = undefined; } },
                    start: function (params) { this.active = true; this.params = params; }
                });
            };
            // A component made by a script exists for scripts only: the renderer draws nothing for it.
            m.createComponent = function () {
                return function (type) {
                    // Scripts name a type with or without "Component." in front.
                    if (typeof type === 'string' && type.indexOf('.') < 0 && creatable.indexOf('Component.' + type) >= 0) type = 'Component.' + type;
                    if (type === 'Component.Hints') type = 'Component.HintsComponent'; // the older name
                    if (type === 'Component.Script') type = 'Component.ScriptComponent';
                    if (creatable.indexOf(type) < 0) throw unsupported('SceneObject.createComponent of ' + type);
                    var made = 'created:' + (++created);
                    D.things[made] = { kind: 'component', type: type, name: '', object: uid, enabled: true, materials: [] };
                    // A head a script makes follows the first face until the script says otherwise.
                    if (type === 'Component.Head') D.things[made].faceIndex = 0;
                    info.components.push(made);
                    if (type === 'Component.Camera' || type === 'Component.PostEffectVisual' || type === 'Component.Head' ||
                        type === 'Component.Image' || type === 'Component.MLComponent' || type === 'Component.RectangleSetter' ||
                        type === 'Component.MeshVisual' || type === 'Component.RenderMeshVisual')
                        record('create', made, type, '', thing(uid));
                    return thing(made);
                };
            };
            m.setRenderLayer = function () {
                return function (layer) { info.layers = Math.pow(2, +layer || 0); record('property', uid, 'SceneObject', 'layer', info.layers); };
            };
            // The older call: the number of the (lowest) layer the object is on.
            m.getRenderLayer = function () {
                return function () { var n = 0; for (var mask = info.layers || 1; mask >= 2 && mask % 2 < 1; mask = Math.floor(mask / 2)) ++n; return n; };
            };
            m.getComponent = function () { return function (type) { return matching(type)[0] || null; }; };
            m.getFirstComponent = m.getComponent; // the older name of the same call
            m.getComponents = function () { return matching; };
            m.getComponentCount = function () { return function (type) { return matching(type).length; }; };
            m.getComponentByIndex = function () { return function (type, i) { return matching(type)[i] || null; }; };
            m.getChildrenCount = function () { return function () { return info.children.length; }; };
            m.copyWholeHierarchy = function () {
                return function (source) {
                    var uidOf = source && source.__uid !== undefined ? source.__uid : source;
                    var uids = {};
                    var made = cloneHierarchy(uidOf, uid, uids);
                    if (!made) return null;
                    info.children.push(made);
                    record('create', made, 'SceneObject', D.things[made].name, thing(uid));
                    // For the renderer, which copies the stored subtree under the same UIDs (see LensSceneWrites::Graft).
                    record('graft', made, 'SceneObject', uidOf, JSON.stringify({ owner: uid, uids: uids }));
                    // A copy's scripts run as the scene's do, on the copy's own components, so
                    // what they put on `script.api` is there when the caller reads it straight
                    // after (the playset's buttons copy their prototype and call its api).
                    if (startEntry) {
                        D.scripts.forEach(function (entry) {
                            if (Object.prototype.hasOwnProperty.call(uids, entry.component))
                                startEntry(withCopiedUids(entry, uids));
                        });
                    }
                    return thing(made);
                };
            };
            // The newer name: a copy of another object's subtree, added under this one.
            m.copySceneObject = m.copyWholeHierarchy;
            // The same copy, with the materials it uses. The renderer draws the stored
            // materials of the copy, so the materials are not cloned here.
            m.copyWholeHierarchyAndAssets = m.copyWholeHierarchy;
            m.descriptionString = function () { return info.name || ''; };
            m.getAllComponents = function () {
                return function () { return (info.components || []).map(thing); };
            };
            m.getChild = function () { return function (i) { return thing(info.children[i]); }; };
            m.setParent = function () {
                return function (parent) {
                    var uidOf = parent && parent.__uid !== undefined ? parent.__uid : null;
                    if (uidOf === (info.parent || null)) return;
                    // Out of the old parent's children (or the scene's roots) and into the new one's.
                    var leave = info.parent && D.things[info.parent] ? D.things[info.parent].children : D.roots;
                    var at = leave ? leave.indexOf(uid) : -1;
                    if (at >= 0) leave.splice(at, 1);
                    var join = uidOf && D.things[uidOf] ? D.things[uidOf].children : D.roots;
                    if (join && join.indexOf(uid) < 0) join.push(uid);
                    info.parent = uidOf;
                    record('property', uid, 'SceneObject', 'parent', uidOf);
                };
            };
            m.hasParent = function () { return function () { return !!info.parent; }; };
            m.getParent = function () { return function () { return thing(info.parent); }; };
        } else if (info.type === 'Asset.ObjectPrefab' || info.type === 'Asset.Prefab') {
            // An object made from a prefab: scripts get a scene object of their own and
            // add what they need. The prefab's stored subtree is not copied here.
            m.instantiate = function () {
                return function (parent) {
                    // The prefab's stored object, copied with everything below it: its script
                    // components then run as the scene's do at start, so that what they put
                    // on `script.api` is there when instantiate returns.
                    if (info.root && D.things[info.root]) {
                        var above = parent && parent.__uid !== undefined && D.things[parent.__uid] ? parent.__uid : null;
                        var uids = {};
                        var copy = cloneHierarchy(info.root, above, uids);
                        if (above) D.things[above].children.push(copy);
                        record('create', copy, 'SceneObject', D.things[copy].name, above ? thing(above) : null);
                        record('graft', copy, 'SceneObject', uid, JSON.stringify({ owner: above || '', uids: uids }));
                        (D.prefabScripts || []).forEach(function (entry) {
                            if (startEntry && Object.prototype.hasOwnProperty.call(uids, entry.component)) startEntry(withCopiedUids(entry, uids));
                        });
                        return thing(copy);
                    }
                    var made = 'created:' + (++created);
                    D.things[made] = { kind: 'object', type: 'SceneObject', name: info.name || 'Prefab Instance', enabled: true,
                                       components: [], children: [], parent: parent && parent.__uid !== undefined ? parent.__uid : null,
                                       position: [0, 0, 0], rotation: [0, 0, 0, 1], scale: [1, 1, 1], prefab: true };
                    var owner = parent && parent.__uid !== undefined ? parent.__uid : null;
                    if (owner && D.things[owner]) D.things[owner].children.push(made);
                    else D.roots.push(made);
                    record('create', made, 'SceneObject', D.things[made].name, owner ? thing(owner) : null);
                    return thing(made);
                };
            };
        } else if (info.type === 'Asset.Material') {
            m.mainPass = function () { return passProxy(null, uid); };
            m.getPass = function () {
                return function (index) {
                    if (index) throw unsupported('Material.getPass beyond the first pass');
                    return passProxy(null, uid);
                };
            };
            m.getPassCount = function () { return function () { return 1; }; };
            m.isSame = function () { return function (other) { return !!other && other.__uid === uid; }; };
            // Render state a script may read from the material itself.
            ['depthTest', 'depthWrite', 'twoSided', 'blendMode', 'cullMode'].forEach(function (name) {
                m[name] = function () { return state[uid + ':' + name] !== undefined ? state[uid + ':' + name] : (name === 'depthTest' || name === 'depthWrite' ? true : 0); };
            });
            // A copy with its own pass: what the original's pass holds now, including what scripts set.
            m.clone = function () {
                return function () {
                    var made = 'created:' + (++created);
                    D.things[made] = { kind: 'asset', type: 'Asset.Material', name: info.name };
                    D.materials[made] = JSON.parse(JSON.stringify(D.materials[uid]));
                    record('clone', made, 'Asset.Material', 'source', thing(uid));
                    var held = passes[uid] || {}, copy = (passes[made] = {});
                    Object.keys(held).forEach(function (name) {
                        copy[name] = held[name];
                        record('materialPass', made, 'Asset.Material', name, held[name], made);
                    });
                    return thing(made);
                };
            };
        } else if (info.type === 'Asset.AudioTrackAsset') {
            // No sound is played; a track has no provider to ask about.
            m.control = function () { return null; };
        } else if (info.type === 'Asset.RenderMesh') {
            // A mesh asset's control gives the expressions a face mesh carries. This
            // engine's mesh has no expression basis, so the lists are empty and a
            // script that sets weights has them accepted.
            m.control = function () {
                var weights = state[uid + ':weights'] || (state[uid + ':weights'] = {});
                return {
                    getExpressionNames: function () { return []; },
                    getExpressionWeights: function () { return []; },
                    getBlendShapeNames: function () { return []; },
                    getBlendShapeWeights: function () { return []; },
                    setExpressionWeights: function () {},
                    setBlendShapeWeights: function () {},
                    getWeight: function (name) { return weights[String(name)] || 0; },
                    setWeight: function (name, value) { weights[String(name)] = +value || 0; }
                };
            };
            // The mesh's bounds: the engine's meshes are not measured here, so a unit
            // cube stands in, which is what scripts that scale by it expect.
            m.aabbMin = function () { return new vec3(-0.5, -0.5, -0.5); };
            m.aabbMax = function () { return new vec3(0.5, 0.5, 0.5); };
            // A mesh a script built: how many vertices and indices it last said it has.
            m.getVerticesCount = function () { return function () { return info.vertexCount || 0; }; };
            m.getIndicesCount = function () { return function () { return info.indexCount || 0; }; };
        } else if (info.type === 'Asset.Texture') {
            // A picture file's own size; anything else (camera, masks, render targets) is frame-sized.
            var width = function () { return info.width || 1280; }, height = function () { return info.height || 720; };
            m.getWidth = function () { return width; };
            m.getHeight = function () { return height; };
            // A texture a script copies a frame into answers with itself; the renderer has no copy pass yet.
            m.copyFrame = function () { return function () { return thing(uid); }; };
            m.control = function () {
                return new Proxy({}, {
                    get: function (target, name) {
                        if (name === 'getWidth') return width;
                        if (name === 'getHeight') return height;
                        // A provider of this engine's own (a texture a script copies from) has no
                        // held settings; answering nothing lets a script assign it rather than fail.
                        if (name === '__held' || name === '__keys' || name === '__uid') return undefined;
                        // Storing a provider asks (through toPlain) whether it is a rectangle.
                        if (name === 'left' || name === 'right' || name === 'bottom' || name === 'top') return undefined;
                        if (name === 'isLoaded') return function () { return true; };
                        // A still picture is no animated provider; scripts ask before driving one.
                        if (name === 'isOfType') return function () { return false; };
                        if (name === 'isPlaying' || name === 'isPaused') return function () { return false; };
                        if (name === 'getMaskPercentage') return function () { return 0; };
                        if (name === 'setMaskPercentageEnabled' || name === 'setMaskPercentage') return function () {};
                        // The app window's picture picker, and the script's callbacks for a chosen picture.
                        if (name === 'showImagePicker')
                            return function () { photos.push({ texture: uid, action: 'show' }); };
                        if (name === 'hideImagePicker')
                            return function () { photos.push({ texture: uid, action: 'hide' }); };
                        if (name === 'setImageChangedCallback')
                            return function (callback) { state[uid + ':imageChanged'] = { fn: callback, run: current }; };
                        if (name === 'setFilePickedCallback')
                            return function (callback) { state[uid + ':filePicked'] = { fn: callback, run: current }; };
                        if (name === 'copyFrame') return function () { return thing(uid); };
                        if (name === 'getAspect') return function () { return width() / height(); };
                        if (name === 'getFrameCount' || name === 'getCurrentFrame' || name === 'getFramesCount' ||
                            name === 'getCurrentPlayingFrame')
                            return function () { return 0; };
                        if (name === 'getDuration') return function () { return 0; };
                        // A still picture has no playback status; `!!control.getStatus` is
                        // how a script tells a video texture from this one.
                        if (name === 'getStatus') return undefined;
                        if (name === 'getDepth') return function () { return 0; };
                        if (name === 'setFeatheringEnabled' || name === 'setFeatherSharpness' || name === 'setGuidedFilterEnabled' || name === 'setOnFinish') return function () {};
                        // Playback control for an animated picture. It is accepted; the
                        // texture keeps following the clock, as the renderer has no per-texture clock.
                        if (name === 'pauseAtFrame' || name === 'resume' || name === 'play' || name === 'stop' ||
                            name === 'setPlaybackRate' || name === 'setFrame')
                            return function () {};
                        if (typeof name !== 'string') return undefined;
                        throw unsupported('TextureProvider.' + name);
                    }
                });
            };
        }
        return m;
    }

    // An event handler a script adds to (`interaction.onTap.add(fn)`, `object.onDisabled.add(fn)`).
    // The callback belongs to the script that added it, so its errors are reported against that script.
    function handlerFor(uid, name) {
        var key = uid + ':on:' + name;
        if (state[key]) return state[key];
        var callbacks = [], firing = false;
        var handler = {
            enabled: true,
            add: function (callback) {
                if (typeof callback === 'function') callbacks.push({ fn: callback, run: current });
            },
            remove: function (callback) {
                for (var i = callbacks.length - 1; i >= 0; --i)
                    if (callbacks[i].fn === callback) callbacks.splice(i, 1);
            },
            clear: function () { callbacks.length = 0; },
            bind: function (callback) { handler.add(callback); },
            unbind: function (callback) { handler.remove(callback); },
            trigger: function (argument) {
                if (!handler.enabled || firing) return;
                firing = true;
                callbacks.slice().forEach(function (item) {
                    if (item.run && item.run.error) return;
                    attempt(item.run || { error: '' }, function () { item.fn(argument); });
                });
                firing = false;
            }
        };
        state[key] = handler;
        return handler;
    }

    // Whether a touch at (x, y) is on the object a component belongs to. An object with a
    // touch or interaction component takes only the touches on it: it must be enabled with
    // everything above it, and the point must lie in its screen rectangle when it has one
    // (a touchable mesh without a rectangle is not tested and takes every touch). An object
    // with no such component hears every touch, as the engine has it.
    function touchReaches(componentUid, x, y) {
        var component = D.things[componentUid], object = component && D.things[component.object];
        if (!object || !object.components) return true;
        var touchable = false, rectangle = null;
        object.components.forEach(function (uid) {
            var info = D.things[uid];
            if (!info) return;
            if ((info.type === 'Component.TouchComponent' || info.type === 'Component.InteractionComponent') && info.enabled !== false) touchable = true;
            if (info.type === 'Component.ScreenTransform' && !rectangle) rectangle = uid;
        });
        if (!touchable) return true;
        for (var at = component.object; at; at = D.things[at].parent)
            if (!D.things[at] || D.things[at].enabled === false) return false;
        if (!rectangle) return true;
        try { return !!thing(rectangle).containsScreenPoint(new vec2(x, y)); } catch (e) { return true; }
    }
    // The components a touch began on keep it until it ends, wherever it moves.
    var touchHolders = null;
    function touchFilter(phase, x, y) {
        var asked = {};
        var reaches = function (uid) { return asked[uid] !== undefined ? asked[uid] : (asked[uid] = touchReaches(uid, x, y)); };
        if (phase === 'start') { touchHolders = {}; return function (uid) { return (touchHolders[uid] = reaches(uid)); }; }
        if (phase === 'tap' || !touchHolders) return reaches;
        var held = touchHolders;
        return function (uid) { return held[uid] !== undefined ? held[uid] : reaches(uid); };
    }

    // Delivers a gesture to the handler of that name of each touch or interaction component
    // it reaches (`reaches` says which; all of them when it is not given).
    function triggerInteraction(name, argument, reaches) {
        if (!D || !D.things) return;
        Object.keys(D.things).forEach(function (uid) {
            var info = D.things[uid];
            if (info.kind !== 'component' || (info.type !== 'Component.TouchComponent' && info.type !== 'Component.InteractionComponent'))
                return;
            var handler = state[uid + ':on:' + name];
            if (handler && (!reaches || reaches(uid))) handler.trigger(argument);
        });
    }

    function thing(uid) {
        if (uid === undefined || uid === null || uid === '-1:-1') return null;
        if (proxies[uid]) return proxies[uid];
        var info = D.things[uid] || { kind: 'unknown', type: 'Unknown', name: '' };
        var known = members(uid, info), values = state[uid] = {};
        return (proxies[uid] = new Proxy({}, {
            get: function (target, name) {
                if (name === '__uid') return uid;
                if (typeof name !== 'string' || name === '__keys') return undefined;
                if (name in values) return values[name];
                if (info.kind === 'object' && (name === 'onEnabled' || name === 'onDisabled'))
                    return handlerFor(uid, name);
                if (known[name]) return known[name]();
                // Anything else on a script component is what its script put on `script` (undefined when it put nothing).
                if (info.type === 'Component.ScriptComponent' && scriptObjects[uid]) return scriptObjects[uid][name];
                if (name === 'toString') return function () { return '[' + info.type + ' ' + info.name + ']'; };
                throw unsupported(info.type + '.' + name);
            },
            set: function (target, name, value) {
                if (info.type === 'Component.ScriptComponent' && scriptObjects[uid] && name !== 'enabled') {
                    scriptObjects[uid][name] = value;
                    return true;
                }
                if (name === 'colorRenderTargets' && info.type === 'Component.Camera' && Array.isArray(value)) {
                    value.forEach(function (a) { if (a && a.__held) a.__held.owner = uid; });
                    attachmentLists[uid] = value;
                    recordAttachments(uid);
                    return true;
                }
                if (name === 'renderOrder' && info.kind === 'component') info.renderOrder = +value || 0;
                if (info.type === 'Component.Text' && name === 'text') value = value === null || value === undefined ? '' : String(value);
                // A camera's lens, kept as the scene keeps it so that project and unproject follow it.
                if (info.type === 'Component.Camera' && typeof value === 'number') {
                    if (name === 'fov') info.fov = value * 180 / Math.PI;
                    else if (name === 'size' || name === 'near' || name === 'far') info[name] = value;
                    else if (name === 'type') info.cameraType = value;
                    else if (name === 'devicePropertyUsage') info.deviceProperty = value;
                }
                if (info.type === 'Component.ScreenTransform' && (name === 'scale' || name === 'anchors' || name === 'offsets')) {
                    var st = state[uid + ':st'];
                    if (st) st[name] = value;
                    record('property', uid, info.type, name, value);
                    return true;
                }
                // A rotation a script gives a screen rectangle or a text is a quaternion, read back as one.
                if ((info.type === 'Component.ScreenTransform' || info.type === 'Component.Text') && name === 'rotation') {
                    state[uid + ':rotation'] = value;
                    record('property', uid, info.type, name, value);
                    return true;
                }
                if (name === 'control' && info.type === 'Asset.Texture' && value && value.__held) {
                    value.__held.owner = uid;
                    values[name] = value;
                    recordProvider(value);
                    return true;
                }
                // A visual made by a script has no stored material: giving it one gives the renderer its list.
                if (name === 'mainMaterial' && info.kind === 'component' && uid.indexOf('created:') === 0 && value && value.__uid) {
                    info.materials = [value.__uid].concat((info.materials || []).slice(1));
                    values[name] = value;
                    writes.push({ kind: 'property', target: uid, type: info.type, name: 'materials', value: info.materials.slice(), material: '' });
                    return true;
                }
                // The layers an object is on and those a camera draws: kept as the scene keeps them, a mask.
                if ((name === 'renderLayer' && (info.type === 'Component.Camera' || info.type === 'Component.LightSource')) ||
                    (name === 'layer' && info.kind === 'object')) {
                    info.layers = layerNumber(value);
                    record('property', uid, info.type, name, info.layers);
                    return true;
                }
                if (info.type === 'Component.AudioComponent' && name === 'volume' && typeof value === 'number') {
                    info.volume = value;
                    audio.push({ component: uid, path: info.path || '', action: 'volume', volume: value, loop: !!info.loop });
                    return true;
                }
                if (info.type === 'Component.AudioComponent' && name === 'audioTrack') {
                    if (value && value.__uid) {
                        info.audioTrack = value.__uid;
                        var track = D.things[value.__uid];
                        info.path = track && track.path ? track.path : '';
                    }
                    values[name] = value;
                    return true;
                }
                if (name === 'enabled' && info.kind === 'object') {
                    var was = values.enabled === undefined ? true : !!values.enabled;
                    values.enabled = !!value;
                    record('property', uid, info.type, name, values.enabled);
                    if (was !== !!value) {
                        var handler = state[uid + ':on:' + (value ? 'onEnabled' : 'onDisabled')];
                        if (handler) handler.trigger({});
                    }
                    return true;
                }
                if (name === 'renderLayer') value = layerNumber(value);
                values[name] = value;
                // A visual's main pass is its material's: follow a new material.
                if (name === 'mainMaterial' && info.kind === 'component' && info.materials && value && value.__uid)
                    info.materials = [value.__uid].concat(info.materials.slice(1));
                record('property', uid, info.type, name, value);
                return true;
            }
        }));
    }

    function makeScript(entry, run, events) {
        var script = { api: apis[entry.component] || (apis[entry.component] = {}) };
        if (!script.api.addCallback) script.api.addCallback = function () {};
        if (!script.api.removeCallback) script.api.removeCallback = function () {};
        if (!script.api.setSliderValue) script.api.setSliderValue = function () {};
        scriptObjects[entry.component] = script;
        Object.keys(entry.inputs).forEach(function (name) {
            var input = entry.inputs[name];
            if (input.unsupported)
                Object.defineProperty(script, name, {
                    get: function () { throw unsupported('script input of type ' + input.type); }, configurable: true
                });
            else if (input.elements)
                script[name] = input.elements.map(fromPlain);
            else {
                var value = fromPlain(input.value);
                // An input that names a script component the scene no longer has (a prefab
                // component, for one) still gets an object with an `api`, so the template's
                // guards run and report the missing tracker instead of ending the script.
                if (!value && input.type === 'Component.ScriptComponent' && input.value && input.value.ref) {
                    var made = 'created:' + (++created);
                    D.things[made] = { kind: 'component', type: 'Component.ScriptComponent', name: '', object: null, enabled: false, materials: [] };
                    value = thing(made);
                }
                script[name] = value;
            }
        });
        script.getSceneObject = function () { return thing(entry.object); };
        script.getTransform = function () { return transformOf(entry.object); };
        script.createEvent = function (type) { return makeEvent(type, run); };
        // An event taken back is never fired again.
        script.removeEvent = function (event) {
            var at = events.indexOf(event);
            if (at >= 0) events.splice(at, 1);
            if (event) { event.enabled = false; event.callback = null; }
        };
        return script;
    }
    function makeEvent(type, run, owner) {
        // Newer scripts name events with the enum's own value ("SceneEvent.UpdateEvent");
        // the scene's bound events already arrive without the prefix.
        type = String(type);
        if (type.indexOf('SceneEvent.') === 0) type = type.slice(11);
        var event = {
            type: type, run: run, owner: owner || run.component, enabled: true, callback: null,
            bind: function (callback) { this.callback = callback; },
            addCallback: function (callback) { this.callback = callback; },
            // DelayedCallbackEvent: call back once, `seconds` from now.
            reset: function (seconds) { this.fireAt = G.getTime() + (+seconds || 0); },
            getDeltaTime: function () { return delta; },
            getTypeName: function () { return type; },
            // The object of the script component the event was made on.
            getSceneObject: function () { var made = D.things[owner || run.component]; return made && made.object ? thing(made.object) : null; }
        };
        events.push(event);
        return event;
    }

    G.global = G;
    // What kind of device this is, for scripts that turn costly parts off on a slow phone.
    // A desktop is at the top of each scale (the scales run to 5, and a higher figure is faster).
    G.deviceInfoSystem = { performanceIndexes: { ml: 6, cpu: 6, gpu: 6 }, screenScale: 1,
                           isDesktop: function () { return true; }, isMobile: function () { return false; }, isSpectacles: function () { return false; },
                           // 3 is the class these scripts treat as "not a phone" together with an empty model.
                           getDeviceClass: function () { return 3; },
                           // The original client on Windows answers "win" (it prints so for Lens 62273670876). What it gives as
                           // the device's model is not known; scripts look in it for phone names.
                           getTargetOS: function () { return 'win'; }, getOS: function () { return 'win'; }, getDeviceModel: function () { return ''; },
                           isEditor: function () { return false; } };
    // Settings a phone app gets from its service. There is none here, and the original client answers
    // with the default the script passes (Lens 62273670876 prints the outcome), after the script has returned.
    G.ConfigurationReader = { getBooleanAsync: function (name, fallback, callback) { later(function () { callback(fallback); }); } };
    // The phone's language, which scripts use to pick a localised template. The desktop
    // answers English; nothing here reads the machine's own locale.
    G.localizationSystem = { getLanguage: function () { return 'en'; } };
    // Deep links are not followed here; a subscription is accepted and never fires.
    G.uriSystem = { subscribe: function () { return 0; }, unsubscribe: function () {}, openUrl: function () {},
                    isAppInstalled: function () { return false; } };
    G.UriRequestType = { Open: 0, OpenWithBrowser: 1, OpenWithApplication: 2 };
    // The names a script compares `deviceInfoSystem.getOS()` against. The desktop says "win".
    G.OS = { iOS: 'ios', Android: 'android', Windows: 'win', MacOS: 'mac', Linux: 'linux' };
    // Settings a Lens keeps between runs. Nothing is written to disk here; the values
    // live for this process, which is enough for a script that counts taps.
    (function () {
        var saved = {};
        G.persistentStorageSystem = { store: {
            getInt: function (k, fallback) { return saved[k] !== undefined ? saved[k] : (+fallback || 0); },
            putInt: function (k, v) { saved[k] = +v || 0; },
            getFloat: function (k, fallback) { return saved[k] !== undefined ? saved[k] : (+fallback || 0); },
            putFloat: function (k, v) { saved[k] = +v || 0; },
            getString: function (k, fallback) { return saved[k] !== undefined ? saved[k] : (fallback || ''); },
            putString: function (k, v) { saved[k] = String(v); },
            getBool: function (k, fallback) { return saved[k] !== undefined ? !!saved[k] : !!fallback; },
            putBool: function (k, v) { saved[k] = !!v; },
            remove: function (k) { delete saved[k]; },
            has: function (k) { return saved[k] !== undefined; }
        } };
    })();
    G.MeshClassificationFormat = { PerVertex: 0, PerVertexFast: 1 };
    G.CullMode = { Back: 0, Front: 1, None: 2 };
    // Older bundles import helpers with require(). There is no module system here,
    // so a module is a callable stub: `new Module()` works, and any method on the
    // instance is a no-op. This keeps the template's own flow from ending.
    function stubModule() {
        var constructor = function () {};
        return new Proxy(constructor, {
            get: function (target, name) {
                if (name === '__esModule') return true;
                if (name === 'default') return constructor;
                if (typeof name !== 'string') return target[name];
                return function () {};
            },
            apply: function () { return {}; },
            construct: function () {
                return new Proxy({}, {
                    get: function (target, name) {
                        if (typeof name !== 'string') return undefined;
                        return function () {};
                    }
                });
            }
        });
    }
    G.require = function () { return stubModule(); };
    // A model input or output described by name, shape and mode. Nothing is inferred here;
    // the description is kept and `build` hands back a placeholder with the name.
    function mlBuilder(isInput) {
        var held = { name: '', shape: new vec3(1, 1, 1), mode: 0, texture: null, asTexture: false };
        return {
            setName: function (name) { held.name = String(name); return this; },
            setShape: function (shape) { held.shape = shape; return this; },
            setInputTexture: function (texture) { held.texture = texture; return this; },
            setMode: function (mode) { held.mode = mode; return this; },
            setOutputMode: function (mode) { held.mode = mode; held.asTexture = !isInput && mode === 0; return this; },
            setInputMode: function (mode) { held.mode = mode; return this; },
            setTransformer: function () { return this; },
            setSampler: function () { return this; },
            build: function () {
                // A placeholder carries a value: a template sets a condition on one
                // (`inputPlaceholder1.data.set(...)`) and reads the numbers a model gave from another.
                // An input that is not a texture holds as many numbers as its shape says.
                var shape = held.shape || {}, count = Math.round((+shape.x || 1) * (+shape.y || 1) * (+shape.z || 1));
                return { name: held.name, shape: held.shape, mode: held.mode, texture: held.texture, isInput: !!isInput, asTexture: held.asTexture,
                         data: new Float32Array(isInput && !held.texture && count > 0 && count <= 65536 ? count : 0) };
            }
        };
    }
    // The numbers scripts gave the models they built, as JSON: {component: {input: [numbers]}}.
    G.__lensModelInputs = function () {
        var out = {};
        Object.keys(builtModels).forEach(function (uid) {
            var ml = builtModels[uid], given = {};
            Object.keys(ml.inputs).forEach(function (name) {
                var p = ml.inputs[name];
                if (!p.texture && p.data && p.data.length) given[name] = Array.prototype.slice.call(p.data);
            });
            out[uid] = given;
        });
        return JSON.stringify(out);
    };
    // The numbers those models gave: {component: {output: [numbers]}}.
    G.__lensModelOutputs = function (json) {
        var given = JSON.parse(json);
        Object.keys(given).forEach(function (uid) {
            var ml = builtModels[uid];
            if (!ml) return;
            Object.keys(given[uid]).forEach(function (name) {
                if (ml.outputs[name]) ml.outputs[name].data = new Float32Array(given[uid][name]);
            });
        });
        return report();
    };
    G.MachineLearning = { createModel: function () { return { load: function () {}, run: function () { return null; } }; },
                          InferenceMode: { CPU: 0, GPU: 1 }, ModelType: { NeuralNetwork: 0 },
                          FrameTiming: { Update: 0, OnRender: 1, OnDemand: 2 },
                          // The named values a model's inputs and outputs are described with.
                          InputMode: { Texture: 0, Float: 1, Int: 2, Bool: 3 },
                          OutputMode: { Texture: 0, Data: 1, Float: 1, Int: 2, Bool: 3, Classification: 4 },
                          // Descriptions of a model's inputs and outputs. Nothing is inferred here,
                          // so a builder keeps its names and settings and hands back a placeholder.
                          createInputBuilder: function () { return mlBuilder(true); },
                          createOutputBuilder: function () { return mlBuilder(false); } };
    G.GPU = { getGPUClass: function () { return 3; }, isSupported: function () { return true; } };
    // Helpers the template's MathLib expects from the host.
    G.toEuler = function (q) { return q && q.toEuler ? q.toEuler() : new vec3(); };
    G.toQuat = function (e) { return quat.fromEulerVec(e); };
    G.fromEuler = function (x, y, z) { return quat.fromEulerAngles(x, y, z); };
    G.fromEulerVec = function (v) { return quat.fromEulerVec(v); };
    quat.quatFromEuler = quat.fromEulerAngles;
    // A rectangle by its edges, as screen transforms and crop textures take it.
    function Rect(left, right, bottom, top) { this.left = +left || 0; this.right = +right || 0; this.bottom = +bottom || 0; this.top = +top || 0; }
    Rect.prototype.getCenter = function () { return new vec2((this.left + this.right) / 2, (this.bottom + this.top) / 2); };
    Rect.prototype.getSize = function () { return new vec2(this.right - this.left, this.top - this.bottom); };
    Rect.prototype.setCenter = function (point) {
        var centre = this.getCenter(), width = this.right - this.left, height = this.top - this.bottom;
        this.left = point.x - width / 2; this.right = point.x + width / 2;
        this.bottom = point.y - height / 2; this.top = point.y + height / 2;
    };
    Rect.prototype.setSize = function (size) {
        var centre = this.getCenter();
        this.left = centre.x - size.x / 2; this.right = centre.x + size.x / 2;
        this.bottom = centre.y - size.y / 2; this.top = centre.y + size.y / 2;
    };
    G.Rect = { create: function (left, right, bottom, top) { return new Rect(left, right, bottom, top); } };
    // Lenses report their own usage counters here. Nothing is collected or sent.
    // The phone app's own buttons around the picture, which a Lens may hide: the desktop has none.
    G.clientInterfaceSystem = { perform: function () {} };
    G.ClientInterfaceElement = { All: 0, SnapButton: 1, Carousel: 2, TopButtons: 3 };
    G.ClientInterfaceAction = { Show: 0, Hide: 1 };
    // A phone's buzz on a touch: the desktop has none, so the call does nothing.
    G.hapticFeedbackSystem = { hapticFeedback: function () {} };
    G.HapticFeedbackType = { TapticEngine: 0, Vibration: 1 };
    G.analyticsSystem = { setEventValue: function () {}, getEventValue: function () { return undefined; } };
    // Touch blocking decides whether the host app or the Lens gets a touch on a phone. Here the Lens always gets taps.
    G.touchSystem = { touchBlocking: false, enableTouchBlockingException: function () {}, composeTouchBlockingExceptionMask: function () { return 0; },
                      touchBlockingExceptionMask: 0 };
    G.Camera = { Type: { Perspective: 0, Orthographic: 1 },
                 // Names scripts give a made camera's settings. The renderer follows neither setting, so only the
                 // names matter here; the numbers are in the order the scripting reference lists them.
                 DeviceProperty: { None: 0, Aspect: 1, Fov: 2, All: 3 }, DepthBufferMode: { Regular: 0, Logarithmic: 1 },
                 // Two colour attachments: the picture and one more (a wig's strand directions, for its smoothing).
                 getSupportedColorRenderTargetCount: function () { return 2; },
                 createColorRenderTarget: function () {
                     return attachment({ targetTexture: null, inputTexture: null, maskTexture: null, clearColorOption: 0, clearColor: new vec4(0, 0, 0, 0) });
                 } };
    G.ClearColorOption = { None: 0, Background: 1, CustomColor: 2, CustomTexture: 3 };
    // The names a script gives a LookAt's settings. The numbers are the scene's own, which count from one
    // in the order the editor lists the choices (a camera-facing sprite stores 6, ZAimYUp).
    G.LookAtComponent = { AimVectors: { XAimYUp: 1, XAimZUp: 2, YAimXUp: 3, YAimZUp: 4, ZAimXUp: 5, ZAimYUp: 6,
                                        NegativeXAimYUp: 7, NegativeXAimZUp: 8, NegativeYAimXUp: 9, NegativeYAimZUp: 10,
                                        NegativeZAimXUp: 11, NegativeZAimYUp: 12 },
                          LookAtMode: { LookAtPoint: 1, LookAtDirection: 2 },
                          WorldUpVector: { SceneX: 1, SceneY: 2, SceneZ: 3, TargetX: 4, TargetY: 5, TargetZ: 6,
                                           ObjectX: 7, ObjectY: 8, ObjectZ: 9 } };
    // A texture a script makes and what fills it: only a render target of the script's own is
    // provided for. The provider's settings are recorded whole when it is given to a texture
    // (`texture.control = provider`) and again whenever one of them changes after that.
    function recordProvider(provider) {
        var held = provider.__held;
        if (!held.owner) return;
        var v = held.values, size = v.resolution ? toPlain(v.resolution) : [0, 0];
        writes.push({ kind: 'property', target: held.owner, type: 'Asset.Texture', name: 'control', material: '',
                      value: { type: held.type, resolution: Array.isArray(size) ? size : [0, 0], screen: v.useScreenResolution !== false,
                               input: v.inputTexture && v.inputTexture.__uid ? v.inputTexture.__uid : '' } });
    }
    G.assetSystem = {
        // A part of the Lens kept on the service (a model for the device at hand). Nothing is fetched here,
        // and the original client's own attempt fails too ("Asset download failed"): the failure callback is called.
        downloadDeviceDependentAsset: function (onDownloaded, onFailed, id) {
            later(function () { if (typeof onFailed === 'function') onFailed(id); });
        },
        createAsset: function (type) {
            if (type !== 'Texture' && type !== 'Asset.Texture') throw unsupported('assetSystem.createAsset of ' + type);
            var made = 'created:' + (++created);
            D.things[made] = { kind: 'asset', type: 'Asset.Texture', name: '' };
            record('create', made, 'Asset.Texture', '', null);
            return thing(made);
        }
    };
    G.LayerSet = { fromNumber: function (n) { return layerSet(Math.pow(2, +n || 0)); },
                   makeUnique: function () { return layerSet(Math.pow(2, 30)); } };
    // The scene as scripts see it. Objects cannot be made at run time: the renderer has no place for them yet.
    G.scene = new Proxy({}, {
        get: function (target, name) {
            if (name === 'isRecording') return function () { return false; };
            if (name === 'getCameraType') return function () { return 'front'; };
            if (name === 'getRootObjectsCount') return function () { return D.roots.length; };
            if (name === 'getRootObject') return function (i) { return thing(D.roots[i]); };
            // A new, empty object at the top of the scene. The renderer learns of it and of the camera or
            // post effect a script then puts on it; other things on it exist for scripts only.
            if (name === 'createResourceProvider') return function (type) {
                if (type !== 'RenderTargetProvider' && type !== 'Provider.RenderTargetProvider') throw unsupported('ScriptScene.createResourceProvider of ' + type);
                var held = { owner: null, type: 'Provider.RenderTargetProvider',
                             values: { useScreenResolution: true, resolution: new vec2(0, 0), inputTexture: null, clearColorEnabled: true } };
                var provider = new Proxy(held.values, {
                    get: function (target, key) { return key === '__held' ? held : target[key]; },
                    set: function (target, key, value) { target[key] = value; recordProvider(provider); return true; }
                });
                return provider;
            };
            if (name === 'createRenderTargetTexture') return function (width, height) {
                var made = 'created:' + (++created);
                D.things[made] = { kind: 'asset', type: 'Asset.Texture', name: '', width: +width || 1280, height: +height || 720 };
                record('create', made, 'Asset.Texture', '', null);
                return thing(made);
            };
            if (name === 'createSceneObject') return function (objectName) {
                var made = 'created:' + (++created);
                D.things[made] = { kind: 'object', type: 'SceneObject', name: String(objectName || ''), enabled: true, components: [], children: [],
                                   parent: null, position: [0, 0, 0], rotation: [0, 0, 0, 1], scale: [1, 1, 1] };
                D.roots.push(made);
                record('create', made, 'SceneObject', String(objectName || ''), null);
                return thing(made);
            };
            if (typeof name !== 'string') return undefined;
            throw unsupported('ScriptScene.' + name);
        }
    });
    G.isNull = function (value) { return value === null || value === undefined; };
    // A mesh a script builds itself, as templates do for a trail ribbon: the attributes it
    // declares, interleaved vertices and indices. The renderer has no path for a script-made
    // mesh yet, so the calls are answered and the mesh lives only for the script.
    G.MeshTopology = { Triangles: 0, TriangleStrip: 1, Lines: 2, LineStrip: 3, Points: 4 };
    G.MeshIndexType = { UInt16: 0, UInt32: 1 };
    function MeshBuilder(attributes) {
        this.attributes = (attributes || []).map(function (a) {
            return { name: String(a.name), components: +a.components || 0, normalized: !!a.normalized };
        });
        this.topology = G.MeshTopology.Triangles;
        this.indexType = G.MeshIndexType.UInt16;
        this.vertices = [];
        this.indices = [];
    }
    MeshBuilder.prototype.stride = function () {
        return this.attributes.reduce(function (n, a) { return n + a.components; }, 0);
    };
    MeshBuilder.prototype.appendVerticesInterleaved = function (values) {
        for (var i = 0; i < values.length; ++i) this.vertices.push(+values[i] || 0);
    };
    MeshBuilder.prototype.appendIndices = function (values) {
        for (var i = 0; i < values.length; ++i) this.indices.push(+values[i] || 0);
    };
    // The same from a typed array, of which only the first `count` values are taken.
    MeshBuilder.prototype.appendVerticesInterleavedFromTypedArray = function (values, count) {
        var n = count === undefined ? values.length : Math.min(+count || 0, values.length);
        for (var i = 0; i < n; ++i) this.vertices.push(+values[i] || 0);
    };
    MeshBuilder.prototype.appendIndicesFromTypedArray = function (values, count) {
        var n = count === undefined ? values.length : Math.min(+count || 0, values.length);
        for (var i = 0; i < n; ++i) this.indices.push(+values[i] || 0);
    };
    MeshBuilder.prototype.eraseVertices = function (from, count) {
        var stride = this.stride() || 1;
        this.vertices.splice((+from || 0) * stride, count === undefined ? this.vertices.length : (+count || 0) * stride);
    };
    MeshBuilder.prototype.eraseIndices = function (from, count) {
        this.indices.splice(+from || 0, count === undefined ? this.indices.length : +count || 0);
    };
    MeshBuilder.prototype.getVerticesCount = function () {
        var stride = this.stride();
        return stride > 0 ? Math.floor(this.vertices.length / stride) : 0;
    };
    MeshBuilder.prototype.getIndicesCount = function () { return this.indices.length; };
    MeshBuilder.prototype.isValid = function () { return this.attributes.length > 0 && this.stride() > 0; };
    // Pixels a script writes are sent as base64.
    var BASE64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
    function base64OfBytes(bytes) {
        var out = '', i = 0;
        for (; i + 2 < bytes.length; i += 3) {
            var n = (bytes[i] << 16) | (bytes[i + 1] << 8) | bytes[i + 2];
            out += BASE64[(n >> 18) & 63] + BASE64[(n >> 12) & 63] + BASE64[(n >> 6) & 63] + BASE64[n & 63];
        }
        var left = bytes.length - i;
        if (left === 1) {
            var a = bytes[i] << 16;
            out += BASE64[(a >> 18) & 63] + BASE64[(a >> 12) & 63] + '==';
        } else if (left === 2) {
            var b = (bytes[i] << 16) | (bytes[i + 1] << 8);
            out += BASE64[(b >> 18) & 63] + BASE64[(b >> 12) & 63] + BASE64[(b >> 6) & 63] + '=';
        }
        return out;
    }
    // A trail rebuilt every frame can grow without bound if a script never erases it; a record
    // that big is refused rather than sent (the renderer keeps the last one it accepted).
    var MAX_MESH_VALUES = 200000;
    MeshBuilder.prototype.emit = function () {
        if (!this.meshUid) return;
        if (this.vertices.length > MAX_MESH_VALUES || this.indices.length > MAX_MESH_VALUES) return;
        record('mesh', this.meshUid, 'Asset.RenderMesh', '', JSON.stringify({
            attributes: this.attributes, topology: this.topology, indexType: this.indexType,
            vertices: this.vertices, indices: this.indices
        }));
    };
    // The mesh the builder hands out is a scene asset with a UID, so a visual that is
    // given it records a reference the renderer can follow; the same object every call.
    MeshBuilder.prototype.getMesh = function () {
        if (!this.meshUid) {
            this.meshUid = 'created:' + (++created);
            D.things[this.meshUid] = { kind: 'asset', type: 'Asset.RenderMesh', name: '',
                                       vertexCount: this.getVerticesCount(), indexCount: this.getIndicesCount() };
            this.mesh = thing(this.meshUid);
            this.emit();
        }
        return this.mesh;
    };
    MeshBuilder.prototype.updateMesh = function () {
        if (!this.meshUid) { this.getMesh(); return; }
        var held = D.things[this.meshUid];
        held.vertexCount = this.getVerticesCount();
        held.indexCount = this.getIndicesCount();
        this.emit();
    };
    G.MeshBuilder = MeshBuilder;
    // A texture whose pixels a script writes each frame, for instancing data and the like.
    // Each write is recorded whole for the renderer, which owns the live texture.
    G.Colorspace = { RGBA: 0, RGB: 1, R: 2, RA: 3 };
    var PROCEDURAL_CHANNELS = { 0: 4, 1: 3, 2: 1, 3: 2 };
    var MAX_PIXELS = 2000000;
    G.ProceduralTextureProvider = {
        create: function (width, height, colorspace) {
            var w = Math.max(1, +width || 1), h = Math.max(1, +height || 1);
            var space = +colorspace || 0, channels = PROCEDURAL_CHANNELS[space] || 4;
            var made = 'created:' + (++created);
            D.things[made] = { kind: 'asset', type: 'Asset.Texture', name: '', width: w, height: h,
                               channels: channels, procedural: true };
            record('create', made, 'Asset.Texture', '', null);
            return {
                __uid: made, name: '', width: w, height: h, colorspace: space, channels: channels,
                getWidth: function () { return w; },
                getHeight: function () { return h; },
                control: {
                    getWidth: function () { return w; },
                    getHeight: function () { return h; },
                    getAspect: function () { return w / h; },
                    setPixels: function (x, y, pixelWidth, pixelHeight, bytes) {
                        if (!bytes || bytes.length > MAX_PIXELS) return;
                        record('proceduralPixels', made, 'Asset.Texture', '', JSON.stringify({
                            x: +x || 0, y: +y || 0, width: +pixelWidth || 0, height: +pixelHeight || 0,
                            channels: channels, pixels: base64OfBytes(bytes)
                        }));
                    },
                    setOnFinish: function () {},
                    resetSize: function (nextWidth, nextHeight) { w = Math.max(1, +nextWidth || w); h = Math.max(1, +nextHeight || h); }
                }
            };
        }
    };
    // How a picture sits in its rectangle: "Fit" keeps the whole picture inside, "Fill" covers it.
    // 0, 1 and 2 are established by captures of the original; the rest follow the usual order.
    G.StretchMode = { Fit: 0, Fill: 1, Stretch: 2, FitHeight: 3, FitWidth: 4, FillAndCut: 5 };
    G.DeviceTrackingMode = { Rotation: 0, Surface: 1, World: 2 };
    // The kinds of drag a ManipulateComponent can be given.
    G.ManipulateType = { Translate: 0, Rotate: 1, Scale: 2 };
    // A head's attachment point, by the numbers scenes store. 0, 2, 4 and 5 are seen in scenes under
    // objects named for them; 1 is taken to be the Candide centre, the one name left for the gap.
    G.AttachmentPointType = { HeadCenter: 0, CandideCenter: 1, TriangleBarycentric: 2, LeftEyeballCenter: 4, RightEyeballCenter: 5 };

    var events = [], runs = [], audio = [], hints = [], photos = [], current = null, now = 0, delta = 1 / 30;
    // The clock scripts read (Tween.js times its animations by Date.now) runs with the frames, not
    // with this computer: started at the real time of day, it advances by the frame time. Otherwise how
    // far an animation has got in a picture depends on how fast the frames before it were drawn
    // (Lens 59385620879: 49.5 from its original drawn on a graphics card, 20.4 and 33.7 in software).
    var RealDate = Date, clockStart = RealDate.now(), timeStart = 0;
    function FrameDate(a, b, c, d, e, f, g) {
        if (!(this instanceof FrameDate)) return new RealDate(FrameDate.now()).toString();
        if (arguments.length === 0) return new RealDate(FrameDate.now());
        if (arguments.length === 1) return new RealDate(a);
        return new RealDate(a, b, c === undefined ? 1 : c, d || 0, e || 0, f || 0, g || 0);
    }
    FrameDate.now = function () { return Math.round(clockStart + (now - timeStart) * 1000); };
    FrameDate.parse = RealDate.parse; FrameDate.UTC = RealDate.UTC; FrameDate.prototype = RealDate.prototype;
    G.Date = FrameDate;
    G.print = function (text) { if (current && current.prints.length < 20) current.prints.push(String(text).slice(0, 200)); };
    // The older scripts' logging functions; nothing is shown, but a call must not fail a script.
    G.info = G.print;
    G.log = G.print;
    G.warn = G.print;
    G.error = G.print;
    G.debug = G.print;
    G.getTime = function () { return now; };
    G.getDeltaTime = function () { return delta; };
    // The runtime's version, which scripts compare against to know what they can use. 77 is
    // where one template starts using ScreenTransforms; answer above it, as a current client does.
    G.getCoreVersion = function () { return 100; };
    function attempt(run, action) {
        current = run;
        try { action(); }
        catch (e) {
            if (!run.error) run.error = String(e && e.message !== undefined ? e.message : e) +
                (e && e.lineNumber && !e.host ? ' (line ' + e.lineNumber + ')' : '');
        }
        current = null;
    }
    // Calls the bound callbacks of the given event types. A script that has
    // failed gets no further calls. Events bound during the pass wait for the next one.
    // `extra` adds members to the argument the callbacks get (a tap's position).
    function fire(types, due, extra) {
        events.slice().forEach(function (event) {
            if (types.indexOf(event.type) < 0 || !event.enabled || typeof event.callback !== 'function' || event.run.error) return;
            if (due && !due(event)) return;
            attempt(event.run, function () {
                var argument = { getTypeName: function () { return event.type; }, getDeltaTime: function () { return delta; } };
                if (extra) Object.keys(extra).forEach(function (key) { argument[key] = extra[key]; });
                event.callback(argument);
            });
        });
    }
    var faceEvents = ['FaceFoundEvent', 'FaceLostEvent', 'MouthOpenedEvent', 'MouthClosedEvent', 'BlinkStartedEvent', 'BlinkFinishedEvent', 'BrowsRaisedEvent', 'BrowsLoweredEvent',
                      'BrowsReturnedToNormalEvent', 'SmileStartedEvent', 'SmileFinishedEvent', 'KissStartedEvent', 'KissFinishedEvent',
                      'MouthWasJustOpenedEvent', 'MouthWasJustClosedEvent', 'BrowsWereJustRaisedEvent', 'BrowsWereJustFrownedEvent',
                      'BrowsWereJustReturnedToNormalEvent', 'SmileJustStartedEvent', 'SmileJustFinishedEvent', 'KissJustStartedEvent', 'KissJustFinishedEvent'];
    // The "Just" form is the same edge as its plain form; scripts bind whichever the
    // Lens Studio version they were written for gave them.
    var justForm = {'MouthOpenedEvent': 'MouthWasJustOpenedEvent', 'MouthClosedEvent': 'MouthWasJustClosedEvent',
                    'BrowsRaisedEvent': 'BrowsWereJustRaisedEvent', 'BrowsLoweredEvent': 'BrowsWereJustFrownedEvent',
                    'BrowsReturnedToNormalEvent': 'BrowsWereJustReturnedToNormalEvent',
                    'SmileStartedEvent': 'SmileJustStartedEvent', 'SmileFinishedEvent': 'SmileJustFinishedEvent',
                    'KissStartedEvent': 'KissJustStartedEvent', 'KissFinishedEvent': 'KissJustFinishedEvent'};
    var hostFired = faceEvents.concat(['OnStartEvent', 'OnEnableEvent', 'TurnOnEvent', 'UpdateEvent', 'LateUpdateEvent', 'DelayedCallbackEvent',
                     'TapEvent', 'TouchStartEvent', 'TouchMoveEvent', 'TouchEndEvent']);
    // Texts whose colours or switches a script has reached, by component UID, and what was last passed on.
    var textStyles = {}, textStylesSent = {};
    function textStyleOf(uid) {
        var rgba = function (c) { return c && c.x !== undefined ? [c.x, c.y, c.z, c.w] : null; };
        var out = {};
        var fill = state[uid + ':textFill'];
        if (fill) out.fill = rgba(fill.color && fill.color.x !== undefined ? fill.color : fill);
        ['outlineSettings', 'dropshadowSettings', 'backgroundSettings'].forEach(function (name) {
            var held = state[uid + ':' + name];
            if (!held) return;
            out[name] = { enabled: !!held.enabled, size: +held.size || 0, color: rgba(held.fill && held.fill.color),
                          offset: held.offset && held.offset.x !== undefined ? [held.offset.x, held.offset.y] : [0, 0] };
        });
        return out;
    }
    function reportTextStyles() {
        Object.keys(textStyles).forEach(function (uid) {
            var now = JSON.stringify(textStyleOf(uid));
            if (textStylesSent[uid] === now) return;
            textStylesSent[uid] = now;
            writes.push({ kind: 'property', target: uid, type: 'Component.Text', name: 'textStyle', value: now, material: '' });
        });
    }
    function report() {
        reportTextStyles();
        runs.forEach(function (run) { run.waiting = []; });
        var fired = hostFired.concat(D.cameraEvent ? [D.cameraEvent] : []);
        events.forEach(function (event) {
            if (fired.indexOf(event.type) < 0 && event.callback && event.run.waiting.indexOf(event.type) < 0)
                event.run.waiting.push(event.type);
        });
        var fresh = writes, freshAudio = audio, freshHints = hints, freshPhotos = photos;
        writes = []; audio = []; hints = []; photos = [];
        return JSON.stringify({ runs: runs, writes: fresh, audio: freshAudio, hints: freshHints, photos: freshPhotos });
    }

    G.__lensStart = function (json) {
        D = JSON.parse(json);
        textStyles = {}; textStylesSent = {};
        writes = []; proxies = {}; passes = {}; state = {}; apis = {}; places = {}; transforms = {}; created = 0; mixers = {}; trackedPlaces = {}; trackedFaces = null;
        events = []; runs = []; audio = []; hints = []; photos = []; now = D.time; scriptObjects = {}; deferred = [];
        clockStart = RealDate.now(); timeStart = now;
        // Libraries (Tween) define globals other scripts use from their top level. Run
        // those components first, as the original loads files before it runs them; scene
        // order alone puts /TweenManager after Lens 17073757228's peel scripts.
        function isLibrary(entry) {
            return (entry.sources || []).some(function (source) { return source.name && source.name.indexOf('Tween/') === 0; });
        }
        function runEntry(entry) {
            var run = { component: entry.component, object: entry.objectName, sources: [], error: entry.problem || '', waiting: [], prints: [] };
            runs.push(run);
            var script = makeScript(entry, run, events);
            entry.sources.forEach(function (source) {
                run.sources.push(source.name);
                // A script file's top-level `this` is the global object: libraries such as Tween.js put themselves there.
                // Older scripts name the script object `self`; binding it as a parameter keeps it
                // captured by the callbacks they register.
                var body = function () { new Function('script', 'self', source.code).call(G, script, script); };
                // A file the scene binds to an event other than startup runs each time that event fires.
                if (source.event) makeEvent(source.event, run).bind(body);
                else if (!run.error) attempt(run, body);
            });
        }
        startEntry = runEntry;
        // A track that starts by itself does so as the Lens starts, to the speakers,
        // before the scripts can stop it.
        Object.keys(D.things).forEach(function (uid) {
            var info = D.things[uid];
            if (info.type !== 'Component.AudioComponent' || info.enabled === false || !info.autoPlay || !info.path) return;
            info.playing = true;
            audio.push({ component: uid, path: info.path, action: 'play',
                         volume: info.volume !== undefined ? +info.volume : 1, loop: !!info.loop });
        });
        D.scripts.forEach(function (entry) { if (isLibrary(entry)) runEntry(entry); });
        D.scripts.forEach(function (entry) { if (!isLibrary(entry)) runEntry(entry); });
        fire(['OnEnableEvent']);
        fire(['OnStartEvent', 'TurnOnEvent']);
        // The original tells a Lens at start that the front camera is on. Lens 54202820875 hides its
        // world objects, a monochrome effect among them, on that event: 13.85 from the original
        // without it, 0.77 with. (Lens 52898210875 starts a shake on it that is over within about a
        // second, before a capture begins: that was once read as the event never firing.)
        if (D.cameraEvent) fire([D.cameraEvent]);
        settleMixers();
        return report();
    };

    // One frame: UpdateEvent, delayed callbacks that are due, then LateUpdateEvent.
    G.__lensUpdate = function (time, step) {
        now = time; delta = step;
        var owed = deferred;
        deferred = [];
        owed.forEach(function (call) { call(); });
        fire(['UpdateEvent']);
        fire(['DelayedCallbackEvent'], function (event) {
            if (event.fireAt === undefined || event.fireAt > now) return false;
            event.fireAt = undefined;
            return true;
        });
        fire(['LateUpdateEvent']);
        settleMixers();
        return report();
    };

    // Where tracking has put objects: { uid: [x, y, z, w, qx, qy, qz] }.
    G.__lensTracked = function (json) {
        var given = JSON.parse(json);
        Object.keys(given).forEach(function (uid) {
            var v = given[uid];
            trackedPlaces[uid] = { p: new vec3(v[0], v[1], v[2]), r: new quat(v[3], v[4], v[5], v[6]), points: v.length > 7 ? v.slice(7) : null };
        });
        return report();
    };

    // The face mesh network's expression weights, one object per face, by name.
    var faceExpressions = [];
    G.__lensExpressions = function (json) {
        faceExpressions = JSON.parse(json);
        return report();
    };
    // The faces tracking found: [[x0, y0, x1, y1, ...], ...], each from 0 to 1.
    G.__lensFaces = function (json) {
        trackedFaces = JSON.parse(json);
        return report();
    };

    // A face event for one face: callbacks say which face they mean with `faceIndex` (0 when unset).
    G.__lensFace = function (type, index) {
        if (faceEvents.indexOf(type) >= 0) {
            var filter = function (event) { return (event.faceIndex || 0) === index; };
            fire([type], filter);
            if (justForm[type]) fire([justForm[type]], filter);
        }
        settleMixers();
        return report();
    };

    // A tap on the picture at (x, y), each from 0 to 1 with y counted from the
    // top: a touch that starts and ends in place, then the tap itself.
    // A raw touch: 0 starts, 1 moves, 2 ends.
    G.__lensTouch = function (phase, x, y) {
        var types = ['TouchStartEvent', 'TouchMoveEvent', 'TouchEndEvent'];
        var handlers = ['onTouchStart', 'onTouchMove', 'onTouchEnd'];
        if (phase >= 0 && phase < 3) {
            var position = function () { return new vec2(x, y); };
            var argument = { getTypeName: function () { return types[phase]; }, getDeltaTime: function () { return delta; },
                             getTapPosition: position, getTouchPosition: position, getTouchId: function () { return 0; } };
            var reaches = touchFilter(['start', 'move', 'end'][phase], x, y);
            fire([types[phase]], function (event) { return reaches(event.owner); }, argument);
            triggerInteraction(handlers[phase], argument, reaches);
            if (phase === 2) touchHolders = null;
            settleMixers();
        }
        return report();
    };

    // The user chose a picture for a texture: its image-changed (or older file-picked) callback runs.
    G.__lensImagePicked = function (uid) {
        var held = state[uid + ':imageChanged'] || state[uid + ':filePicked'];
        if (held && typeof held.fn === 'function' && !(held.run && held.run.error))
            attempt(held.run || { error: '' }, function () { held.fn(); });
        settleMixers();
        return report();
    };

    G.__lensTap = function (x, y) {
        var position = function () { return new vec2(x, y); };
        var touch = function (type) {
            var argument = { getTypeName: function () { return type; }, getDeltaTime: function () { return delta; },
                             getTapPosition: position, getTouchPosition: position, getTouchId: function () { return 0; } };
            fire([type], function (event) { return reaches(event.owner); }, argument);
            triggerInteraction({ 'TouchStartEvent': 'onTouchStart', 'TouchEndEvent': 'onTouchEnd', 'TapEvent': 'onTap' }[type], argument, reaches);
        };
        var reaches = touchFilter('tap', x, y);
        touch('TouchStartEvent');
        touch('TouchEndEvent');
        touch('TapEvent');
        settleMixers();
        return report();
    };
})(this);
)JS";

const char scriptKey[] = "&ar{&m'6M6$_'lwecHk.fpZ5eVc\"1]&s";
// The older encrypted scripts (header version 1) use this shorter key; it is
// the string next to the newer one in the client binary ("some default").
const char scriptKeyV1[] = "some default@key1k31203";

// Allocator with a cap, so a script cannot exhaust memory.
struct HeapBudget {
    size_t used = 0;
    static constexpr size_t limit = 96 * 1024 * 1024;
};
constexpr size_t headerBytes = 16;

void *budgetAlloc(void *udata, duk_size_t size)
{
    auto *budget = static_cast<HeapBudget *>(udata);
    if (size == 0 || size > HeapBudget::limit - budget->used)
        return nullptr;
    auto *block = static_cast<char *>(std::malloc(size + headerBytes));
    if (!block)
        return nullptr;
    std::memcpy(block, &size, sizeof size);
    budget->used += size;
    return block + headerBytes;
}

void budgetFree(void *udata, void *pointer)
{
    if (!pointer)
        return;
    char *block = static_cast<char *>(pointer) - headerBytes;
    size_t size = 0;
    std::memcpy(&size, block, sizeof size);
    static_cast<HeapBudget *>(udata)->used -= size;
    std::free(block);
}

void *budgetRealloc(void *udata, void *pointer, duk_size_t size)
{
    if (!pointer)
        return budgetAlloc(udata, size);
    if (size == 0) {
        budgetFree(udata, pointer);
        return nullptr;
    }
    auto *budget = static_cast<HeapBudget *>(udata);
    char *block = static_cast<char *>(pointer) - headerBytes;
    size_t old = 0;
    std::memcpy(&old, block, sizeof old);
    if (size > old && size - old > HeapBudget::limit - budget->used)
        return nullptr;
    auto *moved = static_cast<char *>(std::realloc(block, size + headerBytes));
    if (!moved)
        return nullptr;
    std::memcpy(moved, &size, sizeof size);
    budget->used = budget->used - old + size;
    return moved + headerBytes;
}

void fatal(void *, const char *message)
{
    fprintf(stderr, "Duktape fatal error: %s\n", message ? message : "unknown");
    std::abort();
}

// A stored value as JSON: number, bool, string or array of numbers. Null when it has another shape.
QJsonValue plainValue(const QJsonObject &node)
{
    const auto stored = node.value("value");
    if (stored.isDouble() || stored.isBool() || stored.isString())
        return stored;
    if (stored.isArray()) {
        for (const auto &item : stored.toArray())
            if (!item.isDouble())
                return {};
        return stored;
    }
    return {};
}

struct Description {
    QJsonObject things, materials;
    QJsonArray scripts;
    QHash<QString, QJsonArray> assets;
    std::function<QByteArray(const QString &)> loadSource;

    QJsonObject source(const QString &assetUid, QString &problem)
    {
        const auto asset = assets.value(assetUid);
        const auto provider = group(asset, "provider");
        const QString path = filePath(provider);
        QByteArray code = path.isEmpty() ? QByteArray() : loadSource(path);
        if (path.endsWith(".ls"))
            code = decodeLensScript(code);
        if (code.isEmpty() && problem.isEmpty())
            problem = QStringLiteral("Could not read script %1.").arg(path.isEmpty() ? assetUid : path);
        // For reading what a Lens does: SNAPCAM_DUMP_SCRIPTS=<folder> writes each script as it is run.
        if (const QString folder = qEnvironmentVariable("SNAPCAM_DUMP_SCRIPTS"); !folder.isEmpty() && !code.isEmpty()) {
            QFile out(QDir(folder).filePath(QFileInfo(path).fileName() + ".js"));
            if (out.open(QIODevice::WriteOnly))
                out.write(code);
        }
        return {{"name", value(asset, "name")}, {"code", QString::fromUtf8(code)}};
    }

    void script(const QJsonArray &object, const QJsonArray &component)
    {
        QString problem;
        QHash<QString, QJsonObject> values;
        for (const auto &entry : group(group(component, "valuesManager"), "values")) {
            const auto item = entry.toObject().value("children").toArray();
            // Older scenes store type and uid twice, so the first of each name is read.
            QString uid;
            QJsonObject stored;
            for (const auto &child : item) {
                const auto node = child.toObject();
                if (node.value("name") == "uid" && uid.isEmpty())
                    uid = node.value("value").toString();
                else if (node.value("name") == "value" && stored.isEmpty())
                    stored = node;
            }
            values.insert(uid, stored);
        }
        QJsonObject inputs;
        // An int input the scene stores in 32 bits: a number above 2^31-1 is the negative it
        // stands for (a combobox's -1 is stored as 4294967295, and scripts index with it).
        const auto intSided = [](const QString &inputType, const QJsonValue &stored) -> QJsonValue {
            if (!inputType.endsWith("IntValue") || !stored.isDouble())
                return stored;
            const double number = stored.toDouble();
            return number >= 2147483648.0 && number <= 4294967295.0 ? QJsonValue(number - 4294967296.0) : stored;
        };
        for (const auto &entry : group(component, "scriptObjects")) {
            const auto item = entry.toObject().value("children").toArray();
            const QString type = value(item, "typename"), uid = value(group(item, "scriptObject"), "uid");
            QJsonObject input{{"type", type}};
            if (!type.startsWith("Value.")) {
                input.insert("value", QJsonObject{{"ref", uid}});
            } else if (values.contains(uid) && !plainValue(values.value(uid)).isNull()) {
                input.insert("value", intSided(type, plainValue(values.value(uid))));
            } else if (values.contains(uid) && type.endsWith("ArrayValue") && values.value(uid).contains("children")) {
                // Elements are plain values, or references to scene items by UID.
                QJsonArray elements;
                bool readable = true;
                for (const auto &elementEntry : values.value(uid).value("children").toArray()) {
                    // Each element is a group holding one "value": a plain value or a group with a UID.
                    const auto element = field(elementEntry.toObject().value("children").toArray(), "value");
                    const QString elementUid = value(element.value("children").toArray(), "uid");
                    // A slot the Lens's author left empty.
                    if (elementEntry.toObject().value("children").toArray().isEmpty())
                        continue;
                    else if (!plainValue(element).isNull())
                        elements.append(plainValue(element));
                    else if (!elementUid.isEmpty() && elementUid != "-1:-1")
                        elements.append(QJsonObject{{"ref", elementUid}});
                    else if (!elementUid.isEmpty())
                        continue; // a ref the author cleared: not an element of the array
                    else
                        readable = false;
                }
                input.insert("elements", elements);
                if (!readable)
                    input.insert("unsupported", true);
            } else {
                input.insert("unsupported", true);
            }
            inputs.insert(value(item, "name"), input);
            if (qEnvironmentVariableIsSet("SNAPCAM_INPUT_REPORT"))
                fprintf(stderr, "input %s = %s\n", qPrintable(value(item, "name")),
                        qPrintable(QString::fromUtf8(QJsonDocument(QJsonArray{input.value("value")}).toJson(QJsonDocument::Compact))));
        }
        QJsonArray sources;
        for (const auto &entry : group(component, "includes"))
            sources.append(source(value(group(entry.toObject().value("children").toArray(), "script"), "uid"), problem));
        for (const auto &entry : group(component, "events")) {
            const auto item = entry.toObject().value("children").toArray();
            // Older scenes name the event bare, newer ones with "SceneEvent." before it.
            QString type = value(group(item, "event"), "eventType");
            if (type.startsWith("SceneEvent."))
                type.remove(0, 11);
            QJsonObject bound = source(value(group(item, "script"), "uid"), problem);
            // Startup events run the file once, at the start.
            // Any other event runs it whenever the host fires that event; one the host never fires leaves it waiting.
            static const QStringList startup{"OnAwakeEvent", "TurnOnEvent", "OnStartEvent"};
            if (!startup.contains(type))
                bound.insert("event", type);
            sources.append(bound);
        }
        scripts.append(QJsonObject{{"component", value(component, "uid")},
                                   {"object", value(object, "uid")},
                                   {"objectName", value(object, "name")},
                                   {"inputs", inputs},
                                   {"sources", sources},
                                   {"problem", problem}});
    }

    // The layers of an object or camera as a mask: newer scenes store 64 bits as little-endian bytes, older ones a number.
    static double layers(const QJsonArray &records, const char *olderName)
    {
        const auto bytes = QByteArray::fromHex(field(records, "layerV2").value("hex").toString().toLatin1());
        if (bytes.size() == 8)
            return double(qFromLittleEndian<quint64>(bytes.constData()));
        return field(records, olderName).value("value").toDouble(0);
    }

    bool placedAbove = false; // while walking: something above the current object places it

    void objects(const QJsonArray &list, const QString &parent, bool enabled, QJsonArray *siblings)
    {
        for (const auto &entry : list) {
            const auto object = entry.toObject().value("children").toArray();
            const QString uid = value(object, "uid");
            const bool own = field(object, "isuserenabled").value("value").toBool(true);
            QJsonArray components, children;
            for (const auto &componentEntry : group(object, "components")) {
                const auto component = componentEntry.toObject().value("children").toArray();
                const QString componentUid = value(component, "uid"), type = value(component, "type");
                const bool componentEnabled = field(component, "isenabled").value("value").toBool(true);
                QJsonArray materialSlots;
                for (const auto &slot : group(component, "materials"))
                    materialSlots.append(value(group(slot.toObject().value("children").toArray(), "material"), "uid"));
                QJsonObject described{{"kind", "component"},
                                      {"type", type},
                                      {"name", value(component, "name")},
                                      {"object", uid},
                                      {"enabled", componentEnabled},
                                      {"materials", materialSlots}};
                // A face mask keeps its face with its points ("landmarks"), other face components on themselves.
                if (field(component, "faceIndex").value("value").isDouble())
                    described.insert("faceIndex", field(component, "faceIndex").value("value").toInt());
                else if (field(group(component, "landmarks"), "faceIndex").value("value").isDouble())
                    described.insert("faceIndex", field(group(component, "landmarks"), "faceIndex").value("value").toInt());
                if (field(component, "renderorder").value("value").isDouble())
                    described.insert("renderOrder", field(component, "renderorder").value("value").toDouble());
                if (type == "Component.ScreenTransform") {
                    described.insert("scale", field(component, "scale").value("value").toArray());
                    described.insert("rotation", field(component, "rotation").value("value").toArray());
                    const auto anchors = group(component, "anchors");
                    described.insert("anchors", QJsonObject{
                        {"left", field(anchors, "left").value("value").toDouble(-1)},
                        {"right", field(anchors, "right").value("value").toDouble(1)},
                        {"bottom", field(anchors, "bottom").value("value").toDouble(-1)},
                        {"top", field(anchors, "top").value("value").toDouble(1)}});
                    // Offsets are in the orthographic camera's units; the host carries them
                    // into the parent's -1..1 for its point conversions.
                    const auto offsets = group(component, "offsets");
                    described.insert("offsets", QJsonObject{
                        {"left", field(offsets, "left").value("value").toDouble(0)},
                        {"right", field(offsets, "right").value("value").toDouble(0)},
                        {"bottom", field(offsets, "bottom").value("value").toDouble(0)},
                        {"top", field(offsets, "top").value("value").toDouble(0)}});
                }
                if (type == "Component.SpriteVisual") {
                    const auto plane = group(component, "proceduralPlane");
                    if (field(plane, "textureStretchMode").value("value").isDouble())
                        described.insert("fillMode", field(plane, "textureStretchMode").value("value").toInt());
                }
                if (type == "Component.LiquifyVisual") {
                    described.insert("radius", field(component, "radius").value("value").toDouble(1));
                    described.insert("intensity", field(component, "coefficient").value("value").toDouble(1));
                }
                if (type == "Component.FaceStretchVisual") {
                    QJsonObject features;
                    for (const auto &item : group(component, "deformationDataBinary")) {
                        const auto feature = item.toObject().value("children").toArray();
                        features.insert(value(feature, "featureName"), field(feature, "featureIntensity").value("value").toDouble(1));
                    }
                    described.insert("features", features);
                }
                if (type == "Component.AnimationMixer") {
                    QJsonArray clips;
                    for (const auto &clipEntry : group(component, "clips")) {
                        const auto stored = clipEntry.toObject().value("children").toArray();
                        // Older mixers do not name their layer; the engine's default is BaseLayer.
                        const QString layer = value(stored, "layer");
                        clips.append(QJsonObject{{"name", value(stored, "name")},
                                                 {"layer", layer.isEmpty() ? QStringLiteral("BaseLayer") : layer},
                                                 {"from", field(stored, "from").value("value").toDouble(0)},
                                                 {"to", field(stored, "to").value("value").toDouble(0)},
                                                 {"speed", field(stored, "speedRatio").value("value").toDouble(1)},
                                                 {"weight", field(stored, "weight").value("value").toDouble(1)},
                                                 {"cycles", field(stored, "cycles").value("value").toInt(-1)},
                                                 {"disabled", field(stored, "disabled").value("value").toBool(false)}});
                    }
                    described.insert("clips", clips);
                    described.insert("autoplay", field(component, "autoplay").value("value").toBool(false));
                }
                if (type == "Component.LookAtComponent") {
                    described.insert("aimVectors", field(component, "aimvector").value("value").toInt(6));
                    described.insert("worldUpVector", field(component, "worldup").value("value").toInt(2));
                    described.insert("lookAtMode", field(component, "lookAtMode").value("value").toInt(1));
                    described.insert("target", value(group(component, "target"), "uid"));
                    described.insert("offsetRotation", field(component, "offsetRot").value("value").toArray());
                }
                if (type == "Component.ManipulateComponent")
                    for (const char *name : {"minDistance", "maxDistance"})
                        if (field(component, name).value("value").isDouble())
                            described.insert(name, field(component, name).value("value").toDouble());
                const QString meshUid = value(group(component, "mesh"), "uid");
                if (!meshUid.isEmpty())
                    described.insert("mesh", meshUid);
                if (field(component, "stretchMode").value("value").isDouble())
                    described.insert("stretchMode", field(component, "stretchMode").value("value").toInt());
                if (type == "Component.SpriteVisual") {
                    const auto plane = group(component, "proceduralPlane");
                    if (field(plane, "textureStretchMode").value("value").isDouble())
                        described.insert("stretchMode", field(plane, "textureStretchMode").value("value").toInt());
                }
                if (type == "Component.HairVisual")
                    described.insert("fallbackMode", field(component, "fallbackModeEnabled").value("value").toBool(false));
                if (type == "Component.AudioComponent") {
                    const QString track = value(group(component, "audiotrack"), "uid");
                    described.insert("audioTrack", track);
                    described.insert("path", filePath(group(assets.value(track), "provider")));
                    described.insert("volume", field(component, "volume").value("value").toDouble(1));
                    described.insert("autoPlay", field(component, "autoPlay").value("value").toBool(false));
                    for (const char *name : {"loop", "looping"})
                        if (field(component, name).value("value").isBool()) {
                            described.insert("loop", field(component, name).value("value").toBool());
                            break;
                        }
                }
                if (type == "Component.Camera") {
                    described.insert("layers", layers(component, "renderLayer"));
                    described.insert("cameraType", field(component, "cameratype").value("value").toInt(0));
                    described.insert("renderOrder", field(component, field(component, "renderOrder").isEmpty() ? "renderorder" : "renderOrder")
                                                        .value("value").toDouble(0));
                    // What it draws into: one entry per colour attachment, as scripts see them.
                    QJsonArray attachments;
                    for (const auto &attachmentEntry : group(component, "mrtColorRenderTargets")) {
                        const auto attachment = attachmentEntry.toObject().value("children").toArray();
                        attachments.append(QJsonObject{{"target", value(group(attachment, "mrtTargetTexture"), "uid")},
                                                       {"option", field(attachment, "clearColorOption").value("value").toInt(0)},
                                                       {"color", field(attachment, "mrtClearColor").value("value").toArray()}});
                    }
                    described.insert("attachments", attachments);
                    if (!attachments.isEmpty())
                        described.insert("renderTarget", attachments.at(0).toObject().value("target").toString());
                    for (const char *name : {"fov", "size", "near", "far"})
                        if (field(component, name).value("value").isDouble())
                            described.insert(name, field(component, name).value("value").toDouble());
                    if (field(component, "deviceProperty").value("value").isDouble())
                        described.insert("deviceProperty", field(component, "deviceProperty").value("value").toInt());
                }
                if (type == "Component.Text") {
                    described.insert("text", field(component, "text").value("value").toString());
                    for (const char *name : {"size", "horizontalAlignment", "verticalAlignment", "horizontalOverflow", "verticalOverflow", "letterSpacing"})
                        if (field(component, name).value("value").isDouble())
                            described.insert(name, field(component, name).value("value").toDouble());
                    described.insert("sizeToFit", field(component, "sizeToFit").value("value").toBool(false));
                    QJsonObject style{{"fill", field(group(component, "textFill"), "color").value("value")}};
                    for (const char *name : {"outlineSettings", "dropshadowSettings", "backgroundSettings"}) {
                        const auto settings = group(component, name);
                        style.insert(name, QJsonObject{{"enabled", field(settings, "enabled").value("value").toBool(false)},
                                                       {"size", field(settings, "size").value("value").toDouble(0)},
                                                       {"offset", field(settings, "offset").value("value")},
                                                       {"color", field(group(settings, "fill"), "color").value("value")}});
                    }
                    described.insert("textStyle", style);
                }
                if (type == "Component.LightSource")
                    described.insert("layers", layers(component, "renderLayer"));
                things.insert(componentUid, described);
                components.append(componentUid);
                if (type == "Component.ScriptComponent" && enabled && own && componentEnabled)
                    script(object, component);
            }
            // Components that place an object, and everything below it, at run time.
            static const QStringList placers{"Component.Head", "Component.ObjectTracking3D", "Component.ObjectTracking",
                                             "Component.DeviceTracking", "Component.WorldTracking", "Component.MarkerTrackingComponent",
                                             "Component.LookAtComponent", "Component.PinToMeshComponent", "Component.Physics.BodyComponent",
                                             "Component.Animation", "Component.AnimationMixer"};
            bool placed = placedAbove;
            QString placer, look; // this object's own, when it has one; its LookAt
            for (const auto &componentEntry : group(object, "components")) {
                const auto component = componentEntry.toObject().value("children").toArray();
                const QString type = value(component, "type");
                // A LookAt that is switched off, or on an object that is, turns nothing.
                if (type == "Component.LookAtComponent" && !(enabled && own && field(component, "isenabled").value("value").toBool(true)))
                    continue;
                if (placers.contains(type)) {
                    placed = true;
                    if (placer.isEmpty() || type == "Component.Head")
                        placer = type;
                    if (type == "Component.LookAtComponent")
                        look = value(component, "uid");
                }
            }
            const bool wasPlaced = placedAbove;
            placedAbove = placed;
            objects(group(object, "children"), uid, enabled && own, &children);
            placedAbove = wasPlaced;
            const auto numbersOf = [&](const char *name, std::initializer_list<double> fallback) {
                const QJsonArray stored = field(object, name).value("value").toArray();
                QJsonArray values;
                int index = 0;
                for (double value : fallback)
                    values.append(stored.size() == int(fallback.size()) ? stored.at(index++).toDouble(value) : value);
                return values;
            };
            things.insert(uid, QJsonObject{{"position", numbersOf("position", {0, 0, 0})},
                                           {"rotation", numbersOf("rotation", {0, 0, 0, 1})},
                                           {"scale", numbersOf("scale", {1, 1, 1})},
                                           {"layers", layers(object, "layer")},
                                           {"tracked", placed},
                                           {"placer", placer},
                                           {"look", look},
                                           {"kind", "object"},
                                           {"type", "SceneObject"},
                                           {"name", value(object, "name")},
                                           {"enabled", own},
                                           {"parent", parent},
                                           {"components", components},
                                           {"children", children}});
            if (siblings)
                siblings->append(uid);
        }
    }
};

QList<float> numbers(const QJsonValue &value)
{
    QList<float> result;
    if (value.isDouble())
        result.append(float(value.toDouble()));
    else if (value.isBool())
        result.append(value.toBool() ? 1.0f : 0.0f);
    else
        for (const auto &item : value.toArray()) {
            if (!item.isDouble())
                return {};
            result.append(float(item.toDouble()));
        }
    return result;
}

template <typename Effect> bool applyTo(QHash<QString, QList<Effect>> &effects, const LensScriptWrite &write,
                                        const QList<float> &values)
{
    bool applied = false;
    for (auto it = effects.begin(); it != effects.end(); ++it) {
        for (auto &effect : it.value()) {
            if (effect.materialUid != write.material)
                continue;
            // The main pass is the first one.
            if (effect.passes.isEmpty())
                continue;
            auto &uniforms = effect.passes[0].uniforms;
            bool found = false;
            for (auto &uniform : uniforms) {
                if (uniform.name == write.name) {
                    uniform.values = values;
                    found = true;
                }
            }
            if (!found)
                uniforms.append({write.name, values});
            applied = true;
        }
    }
    return applied;
}
} // namespace

QByteArray decodeLensScript(const QByteArray &data)
{
    if (data.size() < 4)
        return {};
    // Two encrypted forms: version 2 with the 32-byte key the newer Lenses use,
    // version 1 (the 2017-2018 archives) with a 23-byte key. A plain `.js`
    // member has neither header and is read as it is by the caller.
    const QByteArray header = data.left(4);
    const char *key = nullptr;
    int keyLength = 0;
    if (header == QByteArray("\x02\x00\x00\x00", 4)) {
        key = scriptKey;
        keyLength = 32;
    } else if (header == QByteArray("\x01\x00\x00\x00", 4)) {
        key = scriptKeyV1;
        keyLength = 23;
    } else {
        return {};
    }
    QByteArray plain = data.mid(4);
    for (qsizetype i = 0; i < plain.size(); ++i)
        plain[i] = char(plain[i] ^ key[i % keyLength]);
    for (const char byte : plain) {
        const auto code = static_cast<unsigned char>(byte);
        if (code < 32 && code != '\n' && code != '\r' && code != '\t')
            return {};
    }
    // A wrong key or a damaged file does not survive UTF-8 validation.
    if (QString::fromUtf8(plain).toUtf8() != plain)
        return {};
    return plain;
}

struct LensScriptHost::Heap {
    HeapBudget budget;
    duk_context *context = nullptr;
    QHash<QString, qsizetype> latest; // where each kept write is in the result, by what it sets
};

LensScriptHost::LensScriptHost() : heap(new Heap) {}

LensScriptHost::~LensScriptHost()
{
    if (heap->context)
        duk_destroy_heap(heap->context);
    delete heap;
}

// Reads the JSON a prelude entry point left on the stack into `state`.
QList<LensPhotoRequest> LensScriptHost::takePhotos()
{
    QList<LensPhotoRequest> out;
    out.swap(photos);
    return out;
}

bool LensScriptHost::imagePicked(const QString &texture, QString &error)
{
    if (!heap->context || texture.isEmpty())
        return true;
    duk_get_global_string(heap->context, "__lensImagePicked");
    duk_push_string(heap->context, texture.toUtf8().constData());
    return collect(duk_pcall(heap->context, 1) == 0, error);
}

QList<LensHint> LensScriptHost::takeHints()
{
    QList<LensHint> out;
    out.swap(hints);
    return out;
}

QList<LensAudioAction> LensScriptHost::takeAudio()
{
    QList<LensAudioAction> out;
    out.swap(sounds);
    return out;
}

bool LensScriptHost::collect(bool ok, QString &error)
{
    duk_context *context = heap->context;
    if (!ok) {
        error = QStringLiteral("Script host: %1").arg(QString::fromUtf8(duk_safe_to_string(context, -1)));
        duk_pop(context);
        return false;
    }
    duk_size_t length = 0;
    const char *text = duk_get_lstring(context, -1, &length);
    const auto parsed = QJsonDocument::fromJson(QByteArray(text ? text : "", qsizetype(length))).object();
    duk_pop(context);
    const auto strings = [](const QJsonValue &list) {
        QStringList items;
        for (const auto &item : list.toArray())
            items.append(item.toString());
        return items;
    };
    state.runs.clear();
    for (const auto &entry : parsed.value("runs").toArray()) {
        const auto run = entry.toObject();
        state.runs.append({run.value("component").toString(), run.value("object").toString(), strings(run.value("sources")),
                           run.value("error").toString(), strings(run.value("waiting")), strings(run.value("prints"))});
    }
    // Only the last value of each thing a script sets is kept (every reader of the
    // writes takes the last), so a Lens that animates values each frame does not
    // grow the list without end. A new value takes the old one's place in the order.
    for (const auto &entry : parsed.value("writes").toArray()) {
        const auto write = entry.toObject();
        const LensScriptWrite fresh{write.value("kind").toString(), write.value("target").toString(),
                                    write.value("type").toString(), write.value("name").toString(), write.value("value"),
                                    write.value("material").toString(), false};
        QString key = fresh.kind + QChar(0x1F) + fresh.target + QChar(0x1F) + fresh.name + QChar(0x1F) + fresh.material;
        // A procedural texture is written rectangle by rectangle; each rectangle keeps its
        // last value rather than the whole texture keeping only the final write.
        if (fresh.kind == "proceduralPixels") {
            const auto rect = QJsonDocument::fromJson(fresh.value.toString().toUtf8()).object();
            key += QChar(0x1F) + QStringList{QString::number(rect.value("x").toInt()), QString::number(rect.value("y").toInt()),
                                             QString::number(rect.value("width").toInt()), QString::number(rect.value("height").toInt())}
                                  .join(',');
        }
        const auto found = heap->latest.constFind(key);
        if (found != heap->latest.constEnd() && *found < state.writes.size()) {
            state.writes[*found] = fresh;
        } else {
            heap->latest.insert(key, state.writes.size());
            state.writes.append(fresh);
        }
    }
    for (const auto &entry : parsed.value("audio").toArray()) {
        const auto action = entry.toObject();
        sounds.append({action.value("component").toString(), action.value("path").toString(),
                       action.value("action").toString(), float(action.value("volume").toDouble(1)),
                       action.value("loop").toBool(false)});
    }
    for (const auto &entry : parsed.value("hints").toArray()) {
        const auto hint = entry.toObject();
        hints.append({hint.value("action").toString(), hint.value("id").toString(), hint.value("seconds").toDouble(0)});
    }
    for (const auto &entry : parsed.value("photos").toArray()) {
        const auto photo = entry.toObject();
        photos.append({photo.value("texture").toString(), photo.value("action").toString()});
    }
    if (qEnvironmentVariableIsSet("SNAPCAM_DEBUG_HINTS")) {
        fprintf(stderr, "host hints now %d; runs:", int(hints.size()));
        for (const auto &run : state.runs)
            if (!run.error.isEmpty())
                fprintf(stderr, " [%s: %s]", qPrintable(run.object), qPrintable(run.error));
        fprintf(stderr, "\n");
    }
    return true;
}

namespace {
// Width and height from a PNG's or JPEG's header; empty for anything else.
QSize pictureSize(const QByteArray &data)
{
    const auto byte = [&](qsizetype at) { return at < data.size() ? quint8(data.at(at)) : 0; };
    if (data.startsWith("\x89PNG\r\n\x1a\n") && data.size() >= 24)
        return QSize(int(qFromBigEndian<quint32>(data.constData() + 16)), int(qFromBigEndian<quint32>(data.constData() + 20)));
    if (byte(0) != 0xFF || byte(1) != 0xD8)
        return {};
    // JPEG: walk the segments to the first start-of-frame marker.
    for (qsizetype at = 2; at + 9 < data.size();) {
        if (byte(at) != 0xFF)
            return {};
        const quint8 marker = byte(at + 1);
        if (marker == 0xFF) {
            ++at;
            continue;
        }
        const int length = (byte(at + 2) << 8) | byte(at + 3);
        if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC)
            return QSize((byte(at + 7) << 8) | byte(at + 8), (byte(at + 5) << 8) | byte(at + 6));
        if (length < 2)
            return {};
        at += 2 + length;
    }
    return {};
}
} // namespace

bool LensScriptHost::start(const QJsonArray &records, const std::function<QByteArray(const QString &)> &loadSource,
                           double time, QString &error)
{
    state = {};
    heap->latest.clear();
    if (heap->context)
        duk_destroy_heap(heap->context);
    heap->context = nullptr;
    heap->budget = {};
    Description description;
    description.loadSource = loadSource;
    for (const auto &entry : group(records, "assets")) {
        const auto asset = entry.toObject().value("children").toArray();
        const QString uid = value(asset, "uid"), type = value(asset, "type");
        description.assets.insert(uid, asset);
        QJsonObject thing{{"kind", "asset"}, {"type", type}, {"name", value(asset, "name")}};
        if (type == "Asset.AudioTrackAsset")
            thing.insert("path", filePath(group(asset, "provider")));
        if (type == "Asset.Texture") {
            // A picture file's size, read from its header; other textures are taken to be frame-sized.
            const auto provider = group(asset, "provider");
            const QString path = filePath(provider);
            const QSize size = value(provider, "type") == "Provider.FileTextureProvider" && !path.isEmpty() && loadSource
                                   ? pictureSize(loadSource(path))
                                   : QSize();
            if (!size.isEmpty()) {
                thing.insert("width", size.width());
                thing.insert("height", size.height());
            }
        }
        if (type == "Asset.MLAsset" && loadSource) {
            // What the model gives, by name, as channels, rows and columns: a script that builds the
            // model reads its numbers from arrays of those sizes.
            const QString path = filePath(group(asset, "provider"));
            dnn::Model model;
            QString problem;
            if (!path.isEmpty() && dnn::readModel(loadSource(path), model, problem)) {
                QJsonObject outputs;
                for (auto it = model.outputShapes.constBegin(); it != model.outputShapes.constEnd(); ++it)
                    outputs.insert(QString::fromLatin1(it.key()), QJsonArray{it.value()[0], it.value()[1], it.value()[2]});
                thing.insert("outputs", outputs);
            }
        }
        description.things.insert(uid, thing);
        if (type != "Asset.Material")
            continue;
        QJsonObject properties;
        const auto passes = group(asset, "passes");
        if (!passes.isEmpty()) {
            for (const auto &propertyEntry : group(passes.at(0).toObject().value("children").toArray(), "properties")) {
                const auto property = propertyEntry.toObject().value("children").toArray();
                const auto stored = field(property, "value");
                if (value(property, "type") == "texture")
                    properties.insert(value(property, "name"), QJsonObject{{"ref", value(stored.value("children").toArray(), "uid")}});
                else if (!plainValue(stored).isNull())
                    properties.insert(value(property, "name"), plainValue(stored));
            }
        }
        description.materials.insert(uid, QJsonObject{{"name", value(asset, "name")}, {"props", properties}});
    }
    QJsonArray roots;
    description.objects(group(records, "sceneobjects"), QString(), true, &roots);
    // The object a prefab asset holds (given as the asset's `prefabObject`: see withPrefabObjects) is described as the
    // scene's objects are, but is no part of the scene: a script copies it with instantiate, and only then do the
    // prefab's own scripts run.
    const qsizetype sceneScripts = description.scripts.size();
    for (const auto &entry : group(records, "assets")) {
        const auto asset = entry.toObject().value("children").toArray();
        const QJsonArray held = group(asset, "prefabObject");
        if (held.isEmpty())
            continue;
        QJsonArray root;
        description.objects(held, QString(), true, &root);
        if (root.isEmpty())
            continue;
        QJsonObject thing = description.things.value(value(asset, "uid")).toObject();
        thing.insert("root", root.at(0));
        description.things.insert(value(asset, "uid"), thing);
    }
    QJsonArray prefabScripts;
    while (description.scripts.size() > sceneScripts) {
        prefabScripts.prepend(description.scripts.last());
        description.scripts.removeLast();
    }
    if (description.scripts.isEmpty())
        return true;
    const QByteArray input = QJsonDocument(QJsonObject{{"things", description.things},
                                                       {"materials", description.materials},
                                                       {"scripts", description.scripts},
                                                       {"roots", roots},
                                                       {"prefabScripts", prefabScripts},
                                                       {"time", time},
                                                       // SNAPCAM_CAMERA_EVENT=back or none overrides the event, for comparing.
                                                       {"cameraEvent", qEnvironmentVariable("SNAPCAM_CAMERA_EVENT") == "back" ? "CameraBackEvent" : qEnvironmentVariable("SNAPCAM_CAMERA_EVENT") == "none" ? "" : "CameraFrontEvent"}})
                                 .toJson(QJsonDocument::Compact);
    duk_context *context = duk_create_heap(budgetAlloc, budgetRealloc, budgetFree, &heap->budget, fatal);
    if (!context) {
        error = QStringLiteral("Could not create a script heap.");
        return false;
    }
    heap->context = context;
    if (duk_peval_string(context, prelude) != 0)
        return collect(false, error);
    duk_pop(context);
    duk_get_global_string(context, "__lensStart");
    duk_push_lstring(context, input.constData(), duk_size_t(input.size()));
    return collect(duk_pcall(context, 1) == 0, error);
}

bool LensScriptHost::update(double time, double delta, QString &error)
{
    if (!heap->context)
        return true; // no scripts
    duk_get_global_string(heap->context, "__lensUpdate");
    duk_push_number(heap->context, time);
    duk_push_number(heap->context, delta);
    return collect(duk_pcall(heap->context, 2) == 0, error);
}

bool LensScriptHost::tap(double x, double y, QString &error)
{
    if (!heap->context)
        return true; // no scripts
    duk_get_global_string(heap->context, "__lensTap");
    duk_push_number(heap->context, x);
    duk_push_number(heap->context, y);
    return collect(duk_pcall(heap->context, 2) == 0, error);
}

bool LensScriptHost::touch(int phase, double x, double y, QString &error)
{
    if (!heap->context)
        return true;
    duk_get_global_string(heap->context, "__lensTouch");
    duk_push_int(heap->context, phase);
    duk_push_number(heap->context, x);
    duk_push_number(heap->context, y);
    return collect(duk_pcall(heap->context, 3) == 0, error);
}

bool LensScriptHost::setTracked(const QHash<QString, std::pair<QVector3D, QQuaternion>> &places, QString &error,
                                const QHash<QString, QList<QVector3D>> &points)
{
    if (!heap->context || places.isEmpty())
        return true;
    QJsonObject json;
    for (auto it = places.cbegin(); it != places.cend(); ++it) {
        const QVector3D &p = it->first;
        const QQuaternion &q = it->second;
        QJsonArray entry{p.x(), p.y(), p.z(), q.scalar(), q.x(), q.y(), q.z()};
        for (const QVector3D &point : points.value(it.key())) {
            entry.append(point.x());
            entry.append(point.y());
            entry.append(point.z());
        }
        json.insert(it.key(), entry);
    }
    const QByteArray text = QJsonDocument(json).toJson(QJsonDocument::Compact);
    duk_get_global_string(heap->context, "__lensTracked");
    duk_push_lstring(heap->context, text.constData(), duk_size_t(text.size()));
    return collect(duk_pcall(heap->context, 1) == 0, error);
}

bool LensScriptHost::setFaceExpressions(const QList<QHash<QString, double>> &weights, QString &error)
{
    if (!heap->context)
        return true;
    QJsonArray json;
    for (const QHash<QString, double> &face : weights) {
        QJsonObject object;
        for (auto it = face.constBegin(); it != face.constEnd(); ++it)
            object.insert(it.key(), it.value());
        json.append(object);
    }
    const QByteArray text = QJsonDocument(json).toJson(QJsonDocument::Compact);
    duk_get_global_string(heap->context, "__lensExpressions");
    duk_push_lstring(heap->context, text.constData(), duk_size_t(text.size()));
    return collect(duk_pcall(heap->context, 1) == 0, error);
}

bool LensScriptHost::setModelOutputs(const QHash<QString, QHash<QString, QList<float>>> &outputs, QString &error)
{
    if (!heap->context || outputs.isEmpty())
        return true;
    QJsonObject json;
    for (auto component = outputs.constBegin(); component != outputs.constEnd(); ++component) {
        QJsonObject named;
        for (auto it = component->constBegin(); it != component->constEnd(); ++it) {
            QJsonArray values;
            for (float value : it.value())
                values.append(double(value));
            named.insert(it.key(), values);
        }
        json.insert(component.key(), named);
    }
    const QByteArray text = QJsonDocument(json).toJson(QJsonDocument::Compact);
    duk_get_global_string(heap->context, "__lensModelOutputs");
    duk_push_lstring(heap->context, text.constData(), duk_size_t(text.size()));
    return collect(duk_pcall(heap->context, 1) == 0, error);
}

QHash<QString, QHash<QString, QList<float>>> LensScriptHost::modelInputs()
{
    QHash<QString, QHash<QString, QList<float>>> inputs;
    if (!heap->context)
        return inputs;
    duk_get_global_string(heap->context, "__lensModelInputs");
    if (duk_pcall(heap->context, 0) == 0 && duk_is_string(heap->context, -1)) {
        duk_size_t length = 0;
        const char *text = duk_get_lstring(heap->context, -1, &length);
        const QJsonObject json = QJsonDocument::fromJson(QByteArray(text, qsizetype(length))).object();
        for (auto component = json.constBegin(); component != json.constEnd(); ++component) {
            QHash<QString, QList<float>> named;
            const QJsonObject given = component.value().toObject();
            for (auto it = given.constBegin(); it != given.constEnd(); ++it)
                named.insert(it.key(), numbers(it.value()));
            inputs.insert(component.key(), named);
        }
    }
    duk_pop(heap->context);
    return inputs;
}

bool LensScriptHost::setFaces(const QList<QList<QPointF>> &faces, QString &error)
{
    if (!heap->context)
        return true;
    QJsonArray json;
    for (const QList<QPointF> &face : faces) {
        QJsonArray points;
        for (const QPointF &point : face) {
            points.append(point.x());
            points.append(point.y());
        }
        json.append(points);
    }
    const QByteArray text = QJsonDocument(json).toJson(QJsonDocument::Compact);
    duk_get_global_string(heap->context, "__lensFaces");
    duk_push_lstring(heap->context, text.constData(), duk_size_t(text.size()));
    return collect(duk_pcall(heap->context, 1) == 0, error);
}

bool LensScriptHost::faceEvent(const QString &type, int faceIndex, QString &error)
{
    if (!heap->context)
        return true; // no scripts
    duk_get_global_string(heap->context, "__lensFace");
    const QByteArray name = type.toUtf8();
    duk_push_lstring(heap->context, name.constData(), duk_size_t(name.size()));
    duk_push_int(heap->context, faceIndex);
    return collect(duk_pcall(heap->context, 2) == 0, error);
}

bool runLensScripts(const QJsonArray &records, const std::function<QByteArray(const QString &)> &loadSource,
                    double time, LensScriptResult &result, QString &error)
{
    LensScriptHost host;
    const bool ok = host.start(records, loadSource, time, error);
    result = host.result();
    return ok;
}

QHash<QString, bool> scriptEnabledStates(LensScriptResult &result)
{
    QHash<QString, bool> states;
    for (auto &write : result.writes) {
        if (write.kind == "property" && write.name == "enabled" && write.value.isBool() &&
            (write.type == "SceneObject" || write.type.startsWith("Component."))) {
            states.insert(write.target, write.value.toBool());
            write.applied = true;
        }
    }
    return states;
}

void applyScriptWrites(LensScriptResult &result, LensDrawList &draws)
{
    for (auto &write : result.writes) {
        if (write.kind != "componentPass" && write.kind != "materialPass")
            continue;
        const QList<float> values = numbers(write.value);
        if (values.isEmpty())
            continue;
        const bool post = applyTo(draws.postEffects, write, values), face = applyTo(draws.faceEffects, write, values),
                   image = applyTo(draws.imageEffects, write, values), mesh = applyTo(draws.meshEffects, write, values),
                   eyes = applyTo(draws.eyeColorEffects, write, values);
        write.applied = post || face || image || mesh || eyes;
    }
}

QHash<QString, std::pair<double, double>> scriptLiquify(LensScriptResult &result)
{
    QHash<QString, std::pair<double, double>> values;
    for (auto &write : result.writes) {
        if (write.kind != "property" || write.type != "Component.LiquifyVisual" || !write.value.isDouble() ||
            (write.name != "radius" && write.name != "intensity"))
            continue;
        if (!values.contains(write.target))
            values.insert(write.target, {std::nan(""), std::nan("")});
        (write.name == "radius" ? values[write.target].first : values[write.target].second) = write.value.toDouble();
        write.applied = true;
    }
    return values;
}

QHash<QString, QHash<QString, double>> scriptStretchWeights(LensScriptResult &result)
{
    QHash<QString, QHash<QString, double>> weights;
    for (auto &write : result.writes) {
        if (write.kind != "stretch" || !write.value.isDouble())
            continue;
        weights[write.target].insert(write.name, write.value.toDouble());
        write.applied = true;
    }
    return weights;
}

QHash<QString, QHash<QString, LensClipState>> scriptClipStates(LensScriptResult &result)
{
    QHash<QString, QHash<QString, LensClipState>> states;
    for (auto &write : result.writes) {
        const QList<float> values = write.kind == "mixer" ? numbers(write.value) : QList<float>();
        if (values.size() != 3)
            continue;
        states[write.target].insert(write.name, {values[0], values[1] != 0, values[2]});
        write.applied = true;
    }
    return states;
}

QHash<QString, LensTransformWrite> scriptTransforms(LensScriptResult &result)
{
    QHash<QString, LensTransformWrite> transforms;
    for (auto &write : result.writes) {
        if (write.kind != "transform")
            continue;
        const QList<float> values = numbers(write.value);
        LensTransformWrite &entry = transforms[write.target];
        if (write.name == "position" && values.size() == 3) {
            entry.position = QVector3D(values[0], values[1], values[2]);
            entry.hasPosition = true;
        } else if (write.name == "scale" && values.size() == 3) {
            entry.scale = QVector3D(values[0], values[1], values[2]);
            entry.hasScale = true;
        } else if (write.name == "rotation" && values.size() == 4) {
            entry.rotation = QQuaternion(values[0], values[1], values[2], values[3]); // w, x, y, z
            entry.hasRotation = true;
        } else {
            continue;
        }
        write.applied = true;
    }
    return transforms;
}

LensSceneWrites scriptSceneWrites(LensScriptResult &result)
{
    LensSceneWrites writes;
    for (auto &write : result.writes) {
        if (write.kind == "clone" && write.type == "Asset.Material") {
            const QString source = write.value.toObject().value("ref").toString();
            if (!source.isEmpty()) {
                writes.materialClones.append({write.target, source});
                write.applied = true;
            }
            continue;
        }
        if (write.kind == "property" && write.name == "gravity" && write.type == "Component.HairVisual" && write.value.isArray() &&
            write.value.toArray().size() == 3) {
            // Rounded, so that a value that only trembles does not count as a new scene.
            const auto xyz = write.value.toArray();
            writes.hairGravity.insert(write.target, {float(std::round(xyz[0].toDouble() * 10) / 10), float(std::round(xyz[1].toDouble() * 10) / 10),
                                                     float(std::round(xyz[2].toDouble() * 10) / 10)});
            write.applied = true;
            continue;
        }
        // Things a script made, and fields it set that the scene stores: both go into the scene before it is read.
        // A mesh a script built: the renderer makes it from the latest record, and a visual given it names it as its mesh.
        if (write.kind == "mesh") {
            const QJsonObject built = QJsonDocument::fromJson(write.value.toString().toUtf8()).object();
            if (!built.isEmpty()) {
                writes.scriptMeshes.insert(write.target, built);
                write.applied = true;
            }
            continue;
        }
        if (write.kind == "property" && write.name == "mesh" && (write.type == "Component.RenderMeshVisual" || write.type == "Component.MeshVisual") &&
            write.value.isObject() && write.value.toObject().value("ref").isString()) {
            writes.fields[write.target].insert("mesh", QJsonObject{{"children", QJsonArray{QJsonObject{{"name", "uid"}, {"value", write.value.toObject().value("ref")}}}}});
            write.applied = true;
            continue;
        }
        if (write.kind == "graft") {
            const QJsonObject how = QJsonDocument::fromJson(write.value.toString().toUtf8()).object();
            LensSceneWrites::Graft graft{write.target, write.name, how.value("owner").toString(), {}};
            const QJsonObject uids = how.value("uids").toObject();
            for (auto it = uids.constBegin(); it != uids.constEnd(); ++it)
                graft.uids.insert(it.key(), it.value().toString());
            writes.grafts.append(graft);
            write.applied = true;
            continue;
        }
        // Where a script hung an object: under another, or at the top of the scene (empty).
        if (write.kind == "property" && write.type == "SceneObject" && write.name == "parent" && (write.value.isString() || write.value.isNull())) {
            writes.parents.insert(write.target, write.value.toString());
            write.applied = true;
            continue;
        }
        if (write.kind == "create") {
            writes.made.append({write.target, write.type, write.value.toObject().value("ref").toString(), write.name});
            if (write.type == "SceneObject" && !writes.made.last().owner.isEmpty())
                writes.parents.insert(write.target, writes.made.last().owner);
            write.applied = true;
            continue;
        }
        // Pixels a script wrote into a procedural texture, kept in the order they were written.
        if (write.kind == "proceduralPixels" && write.type == "Asset.Texture") {
            const auto pixels = QJsonDocument::fromJson(write.value.toString().toUtf8()).object();
            if (!pixels.isEmpty()) {
                writes.proceduralPixels[write.target].append(pixels);
                write.applied = true;
            }
            continue;
        }
        const auto uidNode = [](const QString &name, const QString &uid) {
            return QJsonObject{{"name", name}, {"children", QJsonArray{QJsonObject{{"name", "uid"}, {"value", uid.isEmpty() ? QStringLiteral("-1:-1") : uid}}}}};
        };
        if (write.kind == "property" && write.type == "Component.Camera" && write.name == "colorRenderTargets" && write.value.isArray()) {
            QJsonArray attachments;
            for (const auto &entry : write.value.toArray()) {
                const auto attachment = entry.toObject();
                attachments.append(QJsonObject{{"name", ""},
                                               {"children", QJsonArray{uidNode("mrtTargetTexture", attachment.value("target").toString()),
                                                                       uidNode("mrtInputTexture", {}), uidNode("mrtMaskTexture", {}),
                                                                       QJsonObject{{"name", "clearColorOption"}, {"value", attachment.value("option").toInt(0)}},
                                                                       QJsonObject{{"name", "mrtClearColor"}, {"value", attachment.value("color")}}}}});
            }
            writes.fields[write.target].insert("mrtColorRenderTargets", QJsonObject{{"children", attachments}});
            write.applied = true;
            continue;
        }
        if (write.kind == "property" && write.type == "Component.Camera" && (write.name == "renderOrder" || write.name == "renderLayer") &&
            write.value.isDouble()) {
            writes.fields[write.target].insert(write.name, QJsonObject{{"value", write.value}});
            write.applied = true;
            continue;
        }
        // A text's words, size and layout, under the scene's names, and its colours and switches as
        // the script host found them changed.
        if (write.kind == "property" && write.type == "Component.Text") {
            static const QSet<QString> numbers{"size", "horizontalAlignment", "verticalAlignment", "horizontalOverflow", "verticalOverflow", "letterSpacing"};
            if (write.name == "text" && write.value.isString()) {
                writes.fields[write.target].insert("text", QJsonObject{{"value", write.value}});
                write.applied = true;
                continue;
            }
            if (numbers.contains(write.name) && write.value.isDouble()) {
                writes.fields[write.target].insert(write.name, QJsonObject{{"value", write.value}});
                write.applied = true;
                continue;
            }
            if (write.name == "textStyle" && write.value.isString()) {
                const QJsonObject style = QJsonDocument::fromJson(write.value.toString().toUtf8()).object();
                const auto fillOf = [](const QJsonValue &color) {
                    return QJsonArray{QJsonObject{{"name", "mode"}, {"value", 0}}, QJsonObject{{"name", "color"}, {"value", color}}};
                };
                if (style.value("fill").isArray())
                    writes.fields[write.target].insert("textFill", QJsonObject{{"children", fillOf(style.value("fill"))}});
                for (const char *name : {"outlineSettings", "dropshadowSettings", "backgroundSettings"}) {
                    const QJsonObject settings = style.value(name).toObject();
                    if (settings.isEmpty())
                        continue;
                    writes.fields[write.target].insert(
                        name, QJsonObject{{"children", QJsonArray{QJsonObject{{"name", "enabled"}, {"value", settings.value("enabled")}},
                                                                  QJsonObject{{"name", "fill"}, {"children", fillOf(settings.value("color"))}},
                                                                  QJsonObject{{"name", "size"}, {"value", settings.value("size")}},
                                                                  QJsonObject{{"name", "offset"}, {"value", settings.value("offset")}}}}});
                }
                write.applied = true;
                continue;
            }
        }
        // A camera's lens, under the scene's names; its field of view is stored in degrees.
        if (write.kind == "property" && write.type == "Component.Camera" && write.value.isDouble()) {
            static const QHash<QString, QString> stored{{"fov", "fov"}, {"size", "size"}, {"near", "near"}, {"far", "far"},
                                                        {"type", "cameratype"}, {"devicePropertyUsage", "deviceProperty"}};
            if (stored.contains(write.name)) {
                const double given = write.value.toDouble();
                writes.fields[write.target].insert(stored.value(write.name), QJsonObject{{"value", write.name == "fov" ? qRadiansToDegrees(given) : given}});
                write.applied = true;
                continue;
            }
        }
        // A head's face and attachment point, which the scene stores under the scripting names.
        if (write.kind == "property" && write.type == "Component.Head" && (write.name == "faceIndex" || write.name == "attachmentPointType") &&
            write.value.isDouble()) {
            writes.fields[write.target].insert(write.name, QJsonObject{{"value", write.value}});
            write.applied = true;
            continue;
        }
        // A LookAt's settings, under the scene's names for them.
        if (write.kind == "property" && write.type == "Component.LookAtComponent" && write.value.isDouble()) {
            static const QHash<QString, QString> stored{{"aimVectors", "aimvector"}, {"worldUpVector", "worldup"}, {"lookAtMode", "lookAtMode"}};
            if (stored.contains(write.name)) {
                writes.fields[write.target].insert(stored.value(write.name), QJsonObject{{"value", write.value}});
                write.applied = true;
                continue;
            }
        }
        // A ScreenTransform a script moved or resized: its anchors and scale are scene fields,
        // and every Image below it is placed again from them on the next resolve.
        if (write.kind == "property" && write.type == "Component.ScreenTransform" && write.name == "anchors" && write.value.isObject()) {
            const auto a = write.value.toObject();
            QJsonArray fields;
            for (const char *side : {"left", "right", "bottom", "top"})
                fields.append(QJsonObject{{"name", side}, {"value", a.value(side).toDouble(side[0] == 'l' || side[0] == 'b' ? -1 : 1)}});
            writes.fields[write.target].insert("anchors", QJsonObject{{"children", fields}});
            write.applied = true;
            continue;
        }
        if (write.kind == "property" && write.type == "Component.ScreenTransform" && write.name == "scale" && write.value.isArray()) {
            writes.fields[write.target].insert("scale", QJsonObject{{"value", write.value}});
            write.applied = true;
            continue;
        }
        // A visual's place in its camera's drawing order, stored in the scene as "renderorder".
        if (write.kind == "property" && write.name == "renderOrder" && write.value.isDouble() && write.type.startsWith("Component.") &&
            write.type != "Component.Camera") {
            writes.fields[write.target].insert("renderorder", QJsonObject{{"value", write.value}});
            write.applied = true;
            continue;
        }
        // The texture a camera draws into, in the scene's older form of the field.
        if (write.kind == "property" && write.type == "Component.Camera" && write.name == "renderTarget" && write.value.isObject()) {
            writes.fields[write.target].insert("rendertarget", QJsonObject{{"children", QJsonArray{QJsonObject{
                                                                   {"name", "uid"}, {"value", write.value.toObject().value("ref").toString()}}}}});
            write.applied = true;
            continue;
        }
        // A made texture's provider: a render target with its size, and the texture it starts from each frame.
        if (write.kind == "property" && write.type == "Asset.Texture" && write.name == "control" && write.value.isObject() &&
            write.value.toObject().value("type") == "Provider.ModelOutputTextureProvider") {
            // A texture a model a script built fills: which component's, and which of its outputs.
            const auto given = write.value.toObject();
            writes.fields[write.target].insert("provider",
                                               QJsonObject{{"children", QJsonArray{QJsonObject{{"name", "type"}, {"value", given.value("type")}},
                                                                                   QJsonObject{{"name", "component"}, {"value", given.value("component")}},
                                                                                   QJsonObject{{"name", "output"}, {"value", given.value("output")}}}}});
            write.applied = true;
            continue;
        }
        if (write.kind == "property" && write.type == "Component.MLComponent" && write.name == "build" && write.value.isObject()) {
            writes.fields[write.target].insert("scriptBuild", QJsonObject{{"value", write.value}});
            write.applied = true;
            continue;
        }
        if (write.kind == "property" && write.type == "Component.RectangleSetter" && write.name == "cropTexture" && write.value.isObject()) {
            writes.fields[write.target].insert("cropTexture", QJsonObject{{"children", uidNode("cropTexture", write.value.toObject().value("ref").toString()).value("children")}});
            write.applied = true;
            continue;
        }
        if (write.kind == "property" && write.type == "Asset.Texture" && write.name == "control" && write.value.isObject()) {
            const auto given = write.value.toObject();
            const QString input = given.value("input").toString();
            writes.fields[write.target].insert(
                "provider", QJsonObject{{"children", QJsonArray{QJsonObject{{"name", "type"}, {"value", given.value("type")}},
                                                                QJsonObject{{"name", "resolution"}, {"value", given.value("resolution")}},
                                                                QJsonObject{{"name", "useScreenResolution"}, {"value", given.value("screen")}},
                                                                uidNode("inputtexture", input),
                                                                QJsonObject{{"name", "clearColorOption"}, {"value", input.isEmpty() ? 0 : 3}}}}});
            write.applied = true;
            continue;
        }
        if (write.kind == "property" && write.type == "SceneObject" && write.name == "layer" && write.value.isDouble()) {
            writes.fields[write.target].insert("layer", QJsonObject{{"value", write.value}});
            write.applied = true;
            continue;
        }
        if (write.kind == "property" && write.name == "materials" && write.value.isArray() && write.type.startsWith("Component.")) {
            QJsonArray materialSlots;
            for (const auto &material : write.value.toArray())
                materialSlots.append(QJsonObject{{"name", ""}, {"children", QJsonArray{uidNode("material", material.toString())}}});
            writes.fields[write.target].insert("materials", QJsonObject{{"children", materialSlots}});
            write.applied = true;
            continue;
        }
        if (write.kind == "property" && write.name == "stretchMode" && write.value.isDouble() && write.type.startsWith("Component.")) {
            writes.componentStretch.insert(write.target, write.value.toInt());
            write.applied = true;
            continue;
        }
        const QString reference = write.value.toObject().value("ref").toString();
        if (reference.isEmpty())
            continue;
        if (write.kind == "property" && write.name == "mainMaterial" && write.type.startsWith("Component.")) {
            writes.componentMaterials.insert(write.target, reference);
            write.applied = true;
        } else if ((write.kind == "componentPass" || write.kind == "materialPass") && !write.material.isEmpty()) {
            // A pass belongs to its material, whichever visual it was reached through.
            writes.materialTextures[write.material].insert(write.name, reference);
            write.applied = true;
        }
    }
    return writes;
}

QHash<QString, QString> scriptCameraMasks(LensScriptResult &result)
{
    QHash<QString, QString> masks;
    for (auto &write : result.writes) {
        const QString texture = write.value.toObject().value("ref").toString();
        if (write.kind == "property" && write.name == "maskTexture" && write.type == "Component.Camera" && !texture.isEmpty()) {
            masks.insert(write.target, texture);
            write.applied = true;
        }
    }
    return masks;
}
