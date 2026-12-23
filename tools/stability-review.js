// node tools/stability-review.js path/to/report.html Elegy=file.csv Futo=file.csv
function analyze(csv, label, exploratory=false) {
  const [header, ...lines] = csv.trim().split(/\r?\n/);
  const wheels = ['fl','fr','rl','rr'];
  const fields = ('seconds speed_ms forward_ms right_ms yaw_left_dps flags wheel_paused pad_valid pad_x pad_ry pad_rx pad_face_mask steer_valid game_input front_est_deg motion_valid wheel_data_valid hb_sent').split(' ')
    .concat(wheels.flatMap(w => ['drive_raw','transfer_raw','brake_raw'].map(k=>w+'_'+k)),
      ['rl','rr'].flatMap(w=>['road_rad_s','spin_rad_s'].map(k=>w+'_'+k)));
  const keys = header.split(',');
  const indices = fields.map(k=>keys.indexOf(k));
  if (indices.includes(-1)) return {label,error:'Missing required telemetry columns'};
  const groups = [];
  let prev, center, group, moving=0, rim=0, drops=0, blocked=false;
  const abs=Math.abs;
  for (const line of lines) {
    const cells=line.split(',');
    const r={};
    fields.forEach((k,i)=>{const v=cells[indices[i]]; r[k]=v?.trim()?Number(v):NaN});
    const ok = r.speed_ms>4 && r.forward_ms>0 && r.motion_valid===1 && r.wheel_data_valid===1 &&
      r.steer_valid===1 && Number.isFinite(r.flags) && !(r.flags&2);
    if(ok && r.wheel_paused===0) rim++;
    if(!ok || r.wheel_paused!==1 || r.pad_valid!==1 || !fields.every(k=>Number.isFinite(r[k]))) {
      prev=center=group=null;
      continue;
    }
    moving++;
    const dt=prev?r.seconds-prev.seconds:0;
    if(dt<=0 || dt>.15 || abs(r.pad_x)>=.05) {
      center=group=null;
      blocked=false;
    } else if(center && abs(r.speed_ms-prev.speed_ms)>Math.max(1.5,30*dt)) {
      if(!blocked) drops++;
      blocked=true;
    }
    prev=r;
    if(abs(r.pad_x)>=.05 || blocked) continue;
    if(!center) center=r;
    const reject=exploratory ? r.game_input!==0 || r.front_est_deg!==0 || r.pad_ry<0 :
      r.seconds-center.seconds<.5 || r.pad_ry<.5;
    if(reject || r.pad_rx<0 || r.pad_rx>=.05 || r.pad_face_mask || r.hb_sent) {
      group=null;
      continue;
    }
    if(!group) {group=[]; groups.push(group)}
    group.push(r);
  }
  const slip=r=>Math.atan2(r.right_ms,r.forward_ms)*180/Math.PI;
  const spin=r=> {
    const a=['rl','rr'].map(w=>{
      const road=r[w+'_road_rad_s'];
      return abs(road)>5?100*abs(r[w+'_spin_rad_s']-road)/abs(road):NaN;
    });
    return (a[0]+a[1])/2;
  };
  const median=a=>a.sort((x,y)=>x-y)[Math.floor(a.length/2)];
  const events=[];
  for(const g of groups) {
    const a=g[0], b=g.at(-1);
    if(b.seconds-a.seconds<.25 || abs(slip(a))<15) continue;
    const peak=f=>Math.max(...g.map(r=>abs(f(r))));
    const split=g.map(r=>{
      const front=r.fl_drive_raw+r.fr_drive_raw, rear=r.rl_drive_raw+r.rr_drive_raw;
      return front>=0 && rear>=0 && front+rear>1 ? 100*front/(front+rear) : NaN;
    }).filter(Number.isFinite);
    const diff=(r,k)=>Math.max(...['f','r'].map(ax=>abs(r[ax+'l_'+k]-r[ax+'r_'+k])));
    const fmt=(x,d=1)=>Number.isFinite(x)?x.toFixed(d):'—';
    const change=f=>fmt(f(a))+' → '+fmt(f(b));
    events.push([fmt(a.seconds,2)+'–'+fmt(b.seconds,2), g.length, fmt(a.speed_ms*3.6),
      fmt(median(g.map(r=>100*r.pad_ry))),change(r=>100*r.pad_ry),change(slip),change(r=>r.yaw_left_dps),change(spin),
      fmt(peak(r=>r.game_input),4), fmt(peak(r=>r.front_est_deg),3),
      fmt(peak(r=>Math.max(...wheels.map(w=>abs(r[w+'_brake_raw'])))),3),
      fmt(peak(r=>diff(r,'drive_raw')),3),fmt(peak(r=>diff(r,'transfer_raw')),3),fmt(median(split))]);
  }
  if(exploratory) return events;
  return {label,moving,rim,drops,events,centered:analyze(csv,label,true)};
}
function display(s) {
  const add=(parent,tag,value='')=>{const el=document.createElement(tag);el.textContent=value;parent.append(el);return el};
  const section=add(document.querySelector('main'),'section');
  add(section,'h2',s.label);
  if(s.error) return add(section,'p',s.error);
  add(section,'p',s.events.length+' qualifying windows · '+s.moving+' moving controller samples · '+s.rim+' moving wheel samples · '+s.drops+' abrupt speed changes excluded until stick moves');
  for(const [title,rows] of [['Original throttle test',s.events],['Exploratory · zero logged steering at any throttle',s.centered]]) {
  if(!rows.length) continue;
  add(section,'h3',title);
  const table=add(add(section,'div'),'table');
  const head=add(table,'tr');
  for(const k of ['Time (s)','Samples','Start km/h','Gas median %','Gas %','Sideslip °','Yaw °/s','Rear slip %','Game input','Front est. °','Brake','Drive Δ','Transfer Δ','Front %']) add(head,'th',k);
  for(const row of rows) {const tr=add(table,'tr');for(const v of row) add(tr,'td',v)}
  }
}
if (require.main===module) {
  const fs=require('node:fs'), path=require('node:path');
  const [out,...args]=process.argv.slice(2);
  if(!out?.endsWith('.html')) throw Error('Specify an output .html file');
  const data=args.map(arg=>{
    const i=arg.indexOf('='), file=arg.slice(i+1);
    return analyze(fs.readFileSync(file,'utf8'),(i<0?'':arg.slice(0,i)+' · ')+path.basename(file));
  });
  console.log(JSON.stringify(data));
  const html = [
    '<!doctype html><meta charset="utf-8"><meta name="viewport" content="width=device-width"><title>Wheel Bridge | Stick release</title>',
    '<style>body{background:#101722;color:#edf5ff;font:16px system-ui;margin:4vw}h2{color:#61e0ce;font-size:18px}p{color:#b4c5db;line-height:1.55;max-width:95ch}section{border-top:1px solid #304054;margin-top:2em}div{overflow:auto}table{border-collapse:collapse;white-space:nowrap;font:14px monospace}th,td{padding:12px 9px;text-align:right}th{color:#fac976;background:#203044}tr:nth-child(odd){background:#182436}input{padding:8px;background:#203044;color:white}</style>',
    '<h1>Wheel Bridge / Stick release</h1><p>Compare runs with similar starting speed, throttle and sideslip. Add a CSV below to compare locally. Refresh to clear added runs. Car names are supplied manually.</p>',
    '<input id="car" placeholder="Car name" aria-label="Car name"> <input id="files" type="file" multiple accept=".csv"><main></main>',
    '<h2>Reading the results</h2><p>Arrows show the first and last samples. Sideslip is right-positive, yaw rate is left-positive. Rear slip averages the absolute difference between tyre spin and road speed divided by absolute road speed on each rear wheel. It does not measure lateral grip. Gas and front share of positive base drive are medians.</p>',
    '<p>Game input, estimated front angle and individual brake are peak magnitudes. Drive and transfer show the largest left/right difference on either axle in raw units. Transfer interpretation and front angle are provisional. No channel directly identifies a stability assist.</p>',
    '<p>Controller only, moving forward above 4 m/s with valid data and no airborne flag. Stick within 5% for 0.5 s, then at least 0.25 s with throttle ≥50%, brake below 5%, no face buttons or sent handbrake and initial sideslip ≥15° in magnitude. Gaps above 150 ms reset timing. Speed jumps above both 1.5 m/s and 30 m/s² truncate the window.</p>',
    '<p>Exploratory rows replace the 0.5 s wait and throttle floor with zero recorded game input and zero estimated steering angle throughout. They can overlap the original rows. Windows end when forward motion stops, including during spins. A dash indicates unavailable data.</p>',
    '<script>',analyze.toString(),display.toString(),
    'const runs='+JSON.stringify(data).replace(/</g,'\\u003c')+'; runs.forEach(display);',
    'document.querySelector("#files").onchange=async e=>{const car=document.querySelector("#car").value||"Unlabelled";for(const f of e.target.files)display(analyze(await f.text(),car+" · "+f.name));e.target.value=""};</script>'
  ].join('\n');
  fs.writeFileSync(out,html);
}
module.exports=analyze;
