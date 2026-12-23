// node tests/js/drive-analysis.test.js
const A = require('../../tools/drive-analysis.js');
const assert = require('assert');
const head = 'seconds,speed_ms,steer,gas,brake,flags,wheel_paused,pad_valid,pad_x,pad_ry,motion_valid,wheel_data_valid,forward_ms,right_ms,yaw_left_dps,hb_sent,steer_valid,game_input,front_est_deg,stick_request,limit';
function csv(hz, segs, uneven) {
  const lines = [head]; let t = 0, seed = 3;
  for (const [dur, slipDeg, speed, gas] of segs) {
    for (let e = 0; e < dur;) {
      const dt = uneven ? (seed = (seed * 1103515245 + 12345) >>> 0, 0.008 + (seed >>> 16) % 1000 / 1000 * 0.05) : 1 / hz;
      const a = slipDeg / 57.2958;
      lines.push([t.toFixed(4), speed, 0, gas, 0, 1, 0, 0, 0, -1, 1, 1, (speed * Math.cos(a)).toFixed(3), (speed * Math.sin(a)).toFixed(3), 30, 0, 1, 0, 0, 0, 0].join(','));
      t += dt; e += dt;
    }
  }
  return lines.join('\n');
}
for (const [hz, uneven] of [[30, false], [60, false], [120, false], [0, true]]) {
  // straight, corner, sustained slide, controlled exit
  let s = A.analyze(csv(hz, [[2, 0, 20, .5], [2, 4, 20, .5], [3, 30, 17, .9], [2, 0, 20, .5]], uneven), 't');
  assert.strictEqual(s.slides.list.length, 1); assert.strictEqual(s.slides.list[0].outcome, 'controlled exit');
  // a committed link
  s = A.analyze(csv(hz, [[1.5, 30, 17, .9], [1.5, -30, 17, .9], [2, 0, 20, .5]], uneven), 't');
  assert.strictEqual(s.slides.list[0].transitions, 1);
  // a brief flick is not a link
  s = A.analyze(csv(hz, [[1.5, 30, 17, .9], [0.08, -20, 17, .9], [1.5, 30, 17, .9], [2, 0, 20, .5]], uneven), 't');
  assert.strictEqual(s.slides.list[0].transitions, 0);
  // a spin: slip past 100 then backwards
  s = A.analyze(csv(hz, [[1.5, 40, 15, 1], [0.5, 120, 14.5, .4], [1, 170, 14, 0]], uneven), 't');
  assert.strictEqual(s.slides.list[0].outcome, 'spin');
  assert.ok(s.slides.list[0].evidence && /Throttle fell from 100% to 40%/.test(s.slides.list[0].evidence));
}
// missing motion is never a zero: an interrupted slide
const broken = csv(30, [[2, 30, 17, .9]], false).split('\n');
broken.push('2.1,17,0,.9,0,1,0,0,0,-1,0,1,,,,0,1,0,0,0,0');
assert.strictEqual(A.analyze(broken.join('\n'), 't').slides.list[0].outcome, 'interrupted');
console.log('drive analysis: slides, links, flicks, spins, evidence and interruptions passed at 30/60/120 Hz and uneven frames');
