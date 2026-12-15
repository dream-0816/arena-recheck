// Local analysis for an upstream results.json. Only Node built-ins are used.
import { readFileSync } from 'node:fs';
import assert from 'node:assert/strict';

function score([w,d,l]) {
  const n = w+d+l;
  assert.ok(n > 0, 'No shared games for this pair');
  return (100*(w+d/2)/n).toFixed(3);
}
function show(key, wdl) {
  console.log(key, wdl.join('/'), score(wdl)+'%');
}
function check(run) {
  const total = [0,0,0];
  for (const group of run.by_size) {
    group.wdl.forEach((x,i) => {total[i]+=x;});
    show(run.event+' '+group.size+'p', group.wdl);
  }
  assert.deepEqual(total,run.wdl);
  assert.equal(+score(total),run.score_percent);
  if(run.paired_maps) {
    const p=run.paired_maps;
    assert.deepEqual([2*p.two_wins+p.win_draw+p.one_each,
      2*p.two_draws+p.win_draw+p.loss_draw,
      2*p.two_losses+p.loss_draw+p.one_each],total);
  }
  show(run.event+' all',total);
}
function inspect(games, left, right) {
  assert.notEqual(left,right);
  assert.ok(Array.isArray(games));
  const tally = new Map();
  const total = [0,0,0];
  const ids = new Set();
  for (const {match,size,result:g} of games) {
    assert.ok(Number.isInteger(match) && !ids.has(match), 'Missing or duplicate match');
    ids.add(match);
    assert.ok(g.valid_for_scoring && g.errors.every(x=>x===0), 'Invalid game or player error, match '+match);
    assert.ok(size===g.names.length && new Set(g.names).size===size && g.ranks.length===size);
    assert.ok(g.ranks.every(x=>Number.isInteger(x) && x>=1 && x<=size));
    const i=g.names.indexOf(left),j=g.names.indexOf(right);
    if(i<0||j<0) continue;
    const k=1+Math.sign(g.ranks[i]-g.ranks[j]);
    if(!tally.has(size)) tally.set(size,[0,0,0]);
    tally.get(size)[k]++;
    total[k]++;
  }
  for(const [size,wdl] of tally) show(size+'p',wdl);
  show('All shared games',total);
}
const [file,left='你的 bot',right='GPT-6 Astra']=process.argv.slice(2);
if(file) {
  inspect(JSON.parse(readFileSync(file,'utf8').replace(/^\uFEFF/,'')),left,right);
} else {
  const data=JSON.parse(readFileSync(new URL('./benchmarks.json',import.meta.url),'utf8'));
  for(const run of data.runs) check(run);
  console.log('Aggregate checks only. Pass a results.json path for game-level tallies.');
}
