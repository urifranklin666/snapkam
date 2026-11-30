#include "lensscript.h"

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
        V.prototype.uniformScale = function (s) { return map(this, function (v) { return v * s; }); };
        V.prototype.dot = function (o) { var self = this; return keys.reduce(function (s, k) { return s + self[k] * o[k]; }, 0); };
        V.prototype.distance = function (o) { return this.sub(o).length; };
        V.prototype.angleTo = function (o) {
            var l = this.length * o.length;
            return l > 0 ? Math.acos(Math.max(-1, Math.min(1, this.dot(o) / l))) : 0;
        };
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
    G.quat = quat;

    var D, writes, proxies, passes, state, apis;

    function toPlain(value) {
        if (value && value.__keys) return value.__keys.map(function (k) { return value[k]; });
        if (value && typeof value === 'object' && value.__uid) return { ref: value.__uid };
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
    // What a script may add to an object: components that need nothing from the renderer,
    // and a camera or a post effect, which the renderer is told of (kind "create").
    var creatable = ['Component.ScriptComponent', 'Component.AudioComponent', 'Component.TouchComponent', 'Component.InteractionComponent',
                     'Component.DeviceTracking', 'Component.Camera', 'Component.PostEffectVisual', 'Component.HintsComponent'];
    // Each script component's own `script` object: what a script puts on it, other scripts read from the component.
    var scriptObjects = {};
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
        if (info.placer && info.placer !== 'Component.Head' && !looks)
            throw unsupported('Transform.' + what + ' of an object that tracking or an animation places');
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
        var layers = {}, order = [];
        (info.clips || []).forEach(function (clip) {
            var length = Math.max(0, clip.to - clip.from);
            var state = { name: clip.name, from: clip.from, to: clip.to, length: length, speed: clip.speed, weight: clip.weight,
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
            layers[clip.name] = state; order.push(state);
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
        if (wanted === 'Component.Script') return type === 'Component.ScriptComponent';
        return isVisual(type) && (wanted === 'Component.Visual' || wanted === 'Component.BaseMeshVisual' ||
            wanted === 'Component.MaterialMeshVisual');
    }

    function members(uid, info) {
        var m = {
            name: function () { return info.name; },
            getTypeName: function () { return function () { return info.type; }; },
            isOfType: function () { return function (type) { return typeMatches(type, info.type); }; }
        };
        if (info.kind === 'component') {
            m.enabled = function () { return info.enabled; };
            m.getSceneObject = function () { return function () { return thing(info.object); }; };
            m.sceneObject = function () { return thing(info.object); };
            m.getTransform = function () { return function () { return transformOf(info.object); }; };
            if (isVisual(info.type)) {
                // Where it comes in its camera's drawing order: read from the scene, and followed when set.
                m.renderOrder = function () { return info.renderOrder || 0; };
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
                m.api = function () { return apis[uid] || (apis[uid] = {}); };
                // Events made on another script component (one a script created, usually) belong to the script that asks.
                m.createEvent = function () {
                    return function (type) {
                        if (!current) throw unsupported('createEvent outside a running script');
                        return makeEvent(type, current);
                    };
                };
            }
            if (info.type === 'Component.SpriteVisual' && info.fillMode !== undefined) {
                // How the picture fills the sprite (0 fit, 1 fill, 2 stretch), as the scene stores it.
                m.fillMode = function () { return info.fillMode; };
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
            if (info.type === 'Component.AnimationMixer') {
                var layerOf = function (name) { var mixer = mixerOf(uid, info); return mixer.layers[name] || null; };
                var onLayer = function (action) {
                    return function () {
                        return function (name, a, b, c) {
                            var state = layerOf(name);
                            if (!state) throw unsupported('an animation layer the mixer does not have: ' + name);
                            return action(state, a, b, c);
                        };
                    };
                };
                m.getLayer = function () { return function (name) { var state = layerOf(name); return state ? state.face : null; }; };
                m.getLayers = function () { return function () { return mixerOf(uid, info).order.map(function (state) { return state.face; }); }; };
                m.start = onLayer(function (state, offset, cycles) { state.begin(offset, cycles); });
                m.startWithCallback = onLayer(function (state, offset, cycles, callback) { state.begin(offset, cycles, callback); });
                m.stop = onLayer(function (state) { state.halt(false); });
                m.pause = onLayer(function (state) { state.halt(true); });
                m.resume = onLayer(function (state) { state.goOn(); });
                m.setWeight = onLayer(function (state, weight) { state.weight = +weight; state.touched = true; });
                m.getWeight = onLayer(function (state) { return state.weight; });
                m.autoplay = function () { return !!info.autoplay; };
            }
            if (info.type === 'Component.Camera') {
                // As stored in the scene. A script's own changes are recorded and not followed by the renderer.
                m.type = function () { return info.cameraType || 0; };
                m.renderOrder = function () { return info.renderOrder || 0; };
                m.colorRenderTargets = function () { return attachmentsOf(uid, info); };
                m.supportedColorRenderTargetCount = function () { return 2; };
                ['fov', 'size', 'near', 'far'].forEach(function (name) {
                    if (info[name] !== undefined) m[name] = function () { return info[name]; };
                });
                m.aspect = function () { return 1280 / 720; };
            }
            // Which face it belongs to, as the scene has it. A script's change is recorded and not followed.
            if (info.faceIndex !== undefined) m.faceIndex = function () { return info.faceIndex; };
            if (info.type === 'Component.Head') {
                // Faces in the picture, as far as this head knows: its own face, once tracking has placed it.
                m.getFacesCount = function () { return function () { return trackedPlaces[info.object] ? 1 : 0; }; };
            }
            if (info.type === 'Component.HintsComponent') {
                // Hints are the phone app's own captions ("open your mouth"); none are shown here.
                m.showHint = function () { return function () { return false; }; };
                m.hideHint = function () { return function () { return false; }; };
            }
            if (info.type === 'Component.DeviceTracking') {
                // A desktop camera does not turn: the device stands upright and still.
                m.requestDeviceTrackingMode = function () { return function () {}; };
                m.isDeviceTrackingModeSupported = function () { return function () { return false; }; };
                m.rotationOptions = function () { return {}; };
            }
            if (info.type === 'Component.LookAtComponent') {
                // Its settings by the scripting names. Setting one is followed by the renderer and by this host.
                m.aimVectors = function () { return info.aimVectors; };
                m.worldUpVector = function () { return info.worldUpVector; };
                m.lookAtMode = function () { return info.lookAtMode; };
                m.target = function () { return thing(info.target || null); };
                m.offsetRotation = function () { var o = info.offsetRotation || [0, 0, 0, 1]; return new quat(o[3], o[0], o[1], o[2]); };
            }
            if (info.type === 'Component.HairVisual') {
                // The original client had the hardware for simulated hair, and scripts decide by this
                // whether to smooth the wig. That the wig is drawn here from its guides, unsimulated,
                // is the renderer's business: the scene's own setting is what scripts are told.
                m.isHardwareSupported = function () { return true; };
                m.fallbackModeEnabled = function () { return !!info.fallbackMode; };
            }
            if (info.type === 'Component.AudioComponent') {
                // Sound is not played by this engine: the calls are accepted and nothing is heard.
                var silent = function () { return function () {}; }, never = function () { return function () { return false; }; };
                m.play = silent; m.stop = silent; m.pause = silent; m.resume = silent; m.setOnFinish = silent;
                m.isPlaying = never; m.isPaused = never;
                m.audioTrack = function () { return null; };
                m.volume = function () { return 1; };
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
            }
        } else if (info.kind === 'object') {
            var matching = function (type) {
                return info.components.filter(function (c) { return typeMatches(type, D.things[c].type); }).map(thing);
            };
            m.enabled = function () { return info.enabled; };
            m.getTransform = function () { return function () { return transformOf(uid); }; };
            // A component made by a script exists for scripts only: the renderer draws nothing for it.
            m.createComponent = function () {
                return function (type) {
                    // Scripts name a type with or without "Component." in front.
                    if (typeof type === 'string' && type.indexOf('.') < 0 && creatable.indexOf('Component.' + type) >= 0) type = 'Component.' + type;
                    if (creatable.indexOf(type) < 0) throw unsupported('SceneObject.createComponent of ' + type);
                    var made = 'created:' + (++created);
                    D.things[made] = { kind: 'component', type: type, name: '', object: uid, enabled: true, materials: [] };
                    info.components.push(made);
                    if (type === 'Component.Camera' || type === 'Component.PostEffectVisual') record('create', made, type, '', thing(uid));
                    return thing(made);
                };
            };
            m.setRenderLayer = function () {
                return function (layer) { record('property', uid, 'SceneObject', 'layer', Math.pow(2, +layer || 0)); };
            };
            m.getRenderLayer = function () { return function () { return 0; }; };
            m.getComponent = function () { return function (type) { return matching(type)[0] || null; }; };
            m.getFirstComponent = m.getComponent; // the older name of the same call
            m.getComponents = function () { return matching; };
            m.getComponentCount = function () { return function (type) { return matching(type).length; }; };
            m.getComponentByIndex = function () { return function (type, i) { return matching(type)[i] || null; }; };
            m.getChildrenCount = function () { return function () { return info.children.length; }; };
            m.getChild = function () { return function (i) { return thing(info.children[i]); }; };
            m.hasParent = function () { return function () { return !!info.parent; }; };
            m.getParent = function () { return function () { return thing(info.parent); }; };
        } else if (info.type === 'Asset.Material') {
            m.mainPass = function () { return passProxy(null, uid); };
            m.getPass = function () {
                return function (index) {
                    if (index) throw unsupported('Material.getPass beyond the first pass');
                    return passProxy(null, uid);
                };
            };
            m.getPassCount = function () { return function () { return 1; }; };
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
        } else if (info.type === 'Asset.Texture') {
            // A picture file's own size; anything else (camera, masks, render targets) is frame-sized.
            var width = function () { return info.width || 1280; }, height = function () { return info.height || 720; };
            m.getWidth = function () { return width; };
            m.getHeight = function () { return height; };
            m.control = function () {
                return new Proxy({}, {
                    get: function (target, name) {
                        if (name === 'getWidth') return width;
                        if (name === 'getHeight') return height;
                        if (name === 'getAspect') return function () { return width() / height(); };
                        if (typeof name !== 'string') return undefined;
                        throw unsupported('TextureProvider.' + name);
                    }
                });
            };
        }
        return m;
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
        scriptObjects[entry.component] = script;
        Object.keys(entry.inputs).forEach(function (name) {
            var input = entry.inputs[name];
            if (input.unsupported)
                Object.defineProperty(script, name, {
                    get: function () { throw unsupported('script input of type ' + input.type); }, configurable: true
                });
            else if (input.elements)
                script[name] = input.elements.map(fromPlain);
            else
                script[name] = fromPlain(input.value);
        });
        script.getSceneObject = function () { return thing(entry.object); };
        script.getTransform = function () { return transformOf(entry.object); };
        script.createEvent = function (type) { return makeEvent(type, run); };
        return script;
    }
    function makeEvent(type, run) {
        var event = {
            type: type, run: run, enabled: true, callback: null,
            bind: function (callback) { this.callback = callback; },
            // DelayedCallbackEvent: call back once, `seconds` from now.
            reset: function (seconds) { this.fireAt = G.getTime() + (+seconds || 0); },
            getTypeName: function () { return type; }
        };
        events.push(event);
        return event;
    }

    G.global = G;
    // What kind of device this is, for scripts that turn costly parts off on a slow phone.
    // A desktop is at the top of each scale (the scales run to 5, and a higher figure is faster).
    G.deviceInfoSystem = { performanceIndexes: { ml: 6, cpu: 6, gpu: 6 }, screenScale: 1,
                           isDesktop: function () { return true; }, isMobile: function () { return false; }, isSpectacles: function () { return false; },
                           // The original client on Windows answers "win" (it prints so for Lens 62273670876). What it gives as
                           // the device's model is not known; scripts look in it for phone names.
                           getTargetOS: function () { return 'win'; }, getDeviceModel: function () { return ''; } };
    // Settings a phone app gets from its service. There is none here, and the original client answers
    // with the default the script passes (Lens 62273670876 prints the outcome), after the script has returned.
    G.ConfigurationReader = { getBooleanAsync: function (name, fallback, callback) { later(function () { callback(fallback); }); } };
    // A rectangle by its edges, as screen transforms and crop textures take it.
    function Rect(left, right, bottom, top) { this.left = +left || 0; this.right = +right || 0; this.bottom = +bottom || 0; this.top = +top || 0; }
    Rect.prototype.getCenter = function () { return new vec2((this.left + this.right) / 2, (this.bottom + this.top) / 2); };
    Rect.prototype.getSize = function () { return new vec2(this.right - this.left, this.top - this.bottom); };
    G.Rect = { create: function (left, right, bottom, top) { return new Rect(left, right, bottom, top); } };
    // Touch blocking decides whether the host app or the Lens gets a touch on a phone. Here the Lens always gets taps.
    G.touchSystem = { touchBlocking: false, enableTouchBlockingException: function () {}, composeTouchBlockingExceptionMask: function () { return 0; },
                      touchBlockingExceptionMask: 0 };
    G.Camera = { Type: { Perspective: 0, Orthographic: 1 },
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
    G.LayerSet = { fromNumber: function (n) { return { __layers: Math.pow(2, +n || 0) }; },
                   makeUnique: function () { return { __layers: Math.pow(2, 30) }; } };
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
    // How a picture sits in its rectangle: "Fit" keeps the whole picture inside, "Fill" covers it.
    // 0, 1 and 2 are established by captures of the original; the rest follow the usual order.
    G.StretchMode = { Fit: 0, Fill: 1, Stretch: 2, FitHeight: 3, FitWidth: 4, FillAndCut: 5 };
    G.DeviceTrackingMode = { Rotation: 0, Surface: 1, World: 2 };

    var events = [], runs = [], current = null, now = 0, delta = 1 / 30;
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
    G.getTime = function () { return now; };
    G.getDeltaTime = function () { return delta; };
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
    var faceEvents = ['FaceFoundEvent', 'FaceLostEvent', 'MouthOpenedEvent', 'MouthClosedEvent', 'BrowsRaisedEvent', 'BrowsLoweredEvent',
                      'BrowsReturnedToNormalEvent', 'SmileStartedEvent', 'SmileFinishedEvent', 'KissStartedEvent', 'KissFinishedEvent'];
    var hostFired = faceEvents.concat(['OnStartEvent', 'TurnOnEvent', 'UpdateEvent', 'LateUpdateEvent', 'DelayedCallbackEvent',
                     'TapEvent', 'TouchStartEvent', 'TouchEndEvent']);
    function report() {
        runs.forEach(function (run) { run.waiting = []; });
        events.forEach(function (event) {
            if (hostFired.indexOf(event.type) < 0 && event.callback && event.run.waiting.indexOf(event.type) < 0)
                event.run.waiting.push(event.type);
        });
        var fresh = writes;
        writes = [];
        return JSON.stringify({ runs: runs, writes: fresh });
    }

    G.__lensStart = function (json) {
        D = JSON.parse(json);
        writes = []; proxies = {}; passes = {}; state = {}; apis = {}; places = {}; transforms = {}; created = 0; mixers = {}; trackedPlaces = {};
        events = []; runs = []; now = D.time; scriptObjects = {}; deferred = [];
        clockStart = RealDate.now(); timeStart = now;
        D.scripts.forEach(function (entry) {
            var run = { component: entry.component, object: entry.objectName, sources: [], error: entry.problem || '', waiting: [], prints: [] };
            runs.push(run);
            var script = makeScript(entry, run, events);
            entry.sources.forEach(function (source) {
                run.sources.push(source.name);
                // A script file's top-level `this` is the global object: libraries such as Tween.js put themselves there.
                var body = function () { new Function('script', source.code).call(G, script); };
                // A file the scene binds to an event other than startup runs each time that event fires.
                if (source.event) makeEvent(source.event, run).bind(body);
                else if (!run.error) attempt(run, body);
            });
        });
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
            trackedPlaces[uid] = { p: new vec3(v[0], v[1], v[2]), r: new quat(v[3], v[4], v[5], v[6]) };
        });
        return report();
    };

    // A face event for one face: callbacks say which face they mean with `faceIndex` (0 when unset).
    G.__lensFace = function (type, index) {
        if (faceEvents.indexOf(type) >= 0)
            fire([type], function (event) { return (event.faceIndex || 0) === index; });
        settleMixers();
        return report();
    };

    // A tap on the picture at (x, y), each from 0 to 1 with y counted from the
    // top: a touch that starts and ends in place, then the tap itself.
    G.__lensTap = function (x, y) {
        var position = function () { return new vec2(x, y); };
        var extra = { getTapPosition: position, getTouchPosition: position, getTouchId: function () { return 0; } };
        fire(['TouchStartEvent'], null, extra);
        fire(['TouchEndEvent'], null, extra);
        fire(['TapEvent'], null, extra);
        settleMixers();
        return report();
    };
})(this);
)JS";

const char scriptKey[] = "&ar{&m'6M6$_'lwecHk.fpZ5eVc\"1]&s";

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
        for (const auto &entry : group(component, "scriptObjects")) {
            const auto item = entry.toObject().value("children").toArray();
            const QString type = value(item, "typename"), uid = value(group(item, "scriptObject"), "uid");
            QJsonObject input{{"type", type}};
            if (!type.startsWith("Value.")) {
                input.insert("value", QJsonObject{{"ref", uid}});
            } else if (values.contains(uid) && !plainValue(values.value(uid)).isNull()) {
                input.insert("value", plainValue(values.value(uid)));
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
                        elements.append(QJsonValue::Null);
                    else if (!plainValue(element).isNull())
                        elements.append(plainValue(element));
                    else if (!elementUid.isEmpty())
                        elements.append(QJsonObject{{"ref", elementUid}});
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
                if (field(component, "faceIndex").value("value").isDouble())
                    described.insert("faceIndex", field(component, "faceIndex").value("value").toInt());
                if (field(component, "renderorder").value("value").isDouble())
                    described.insert("renderOrder", field(component, "renderorder").value("value").toDouble());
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
                        clips.append(QJsonObject{{"name", value(stored, "layer")},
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
                if (type == "Component.HairVisual")
                    described.insert("fallbackMode", field(component, "fallbackModeEnabled").value("value").toBool(false));
                if (type == "Component.Camera") {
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
                    for (const char *name : {"fov", "size", "near", "far"})
                        if (field(component, name).value("value").isDouble())
                            described.insert(name, field(component, name).value("value").toDouble());
                }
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
    if (data.size() < 4 || std::memcmp(data.constData(), "\x02\x00\x00\x00", 4) != 0)
        return {};
    QByteArray plain = data.mid(4);
    for (qsizetype i = 0; i < plain.size(); ++i)
        plain[i] = char(plain[i] ^ scriptKey[i % 32]);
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
        const QString key = fresh.kind + QChar(0x1F) + fresh.target + QChar(0x1F) + fresh.name + QChar(0x1F) + fresh.material;
        const auto found = heap->latest.constFind(key);
        if (found != heap->latest.constEnd() && *found < state.writes.size()) {
            state.writes[*found] = fresh;
        } else {
            heap->latest.insert(key, state.writes.size());
            state.writes.append(fresh);
        }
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
    if (description.scripts.isEmpty())
        return true;
    const QByteArray input = QJsonDocument(QJsonObject{{"things", description.things},
                                                       {"materials", description.materials},
                                                       {"scripts", description.scripts},
                                                       {"roots", roots},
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

bool LensScriptHost::setTracked(const QHash<QString, std::pair<QVector3D, QQuaternion>> &places, QString &error)
{
    if (!heap->context || places.isEmpty())
        return true;
    QJsonObject json;
    for (auto it = places.cbegin(); it != places.cend(); ++it) {
        const QVector3D &p = it->first;
        const QQuaternion &q = it->second;
        json.insert(it.key(), QJsonArray{p.x(), p.y(), p.z(), q.scalar(), q.x(), q.y(), q.z()});
    }
    const QByteArray text = QJsonDocument(json).toJson(QJsonDocument::Compact);
    duk_get_global_string(heap->context, "__lensTracked");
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
        if (write.kind == "create") {
            writes.made.append({write.target, write.type, write.value.toObject().value("ref").toString(), write.name});
            write.applied = true;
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
        // A LookAt's settings, under the scene's names for them.
        if (write.kind == "property" && write.type == "Component.LookAtComponent" && write.value.isDouble()) {
            static const QHash<QString, QString> stored{{"aimVectors", "aimvector"}, {"worldUpVector", "worldup"}, {"lookAtMode", "lookAtMode"}};
            if (stored.contains(write.name)) {
                writes.fields[write.target].insert(stored.value(write.name), QJsonObject{{"value", write.value}});
                write.applied = true;
                continue;
            }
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
