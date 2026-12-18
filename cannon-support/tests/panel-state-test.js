#!/usr/bin/env node
'use strict';
const fs = require('fs');
const vm = require('vm');
const assert = require('assert');
const src = fs.readFileSync('/home/lingt/dsh-app/workpath/kept/round2-20261218/panel/server.js', 'utf8');
const start = src.indexOf('const UNIT_STALE_MS=6000;');
const end = src.indexOf('function stAlive(', start);
assert(start > 0 && end > start);
const block = src.slice(start, end) + '\n;globalThis.__state={svcList,svcStatus,svcAction,refreshUnits,units,getCache:()=>unitCache};';
const unitMap = new Map(Object.entries({
  dsh:'cannon-dsh.service', astr:'cannon-astr.service', clash:'cannon-clash.service',
  stash:'cannon-stash.service', neronet:'cannon-neronet.service', ssh:'sshd.service',
}));
const APPS_LIST = [
  ['dsh','DSH'], ['astr','AstrBot'], ['clash','Clash'], ['stash','Stash'],
  ['neronet','NeroNet'], ['ssh','SSH'], ['screen','显示'], ['usbaudio','USB 耳机'], ['usbrndis','USB 网络'],
].map(([key,label])=>({key,label,port:0,service:{}}));
const APP_BY_KEY = new Map(APPS_LIST.map(a=>[a.key,a]));
function showData(overrides = {}) {
  return [...unitMap.entries()].map(([key,name]) => {
    const st = overrides[key] || ['active','running','123'];
    return `Id=${name}\nActiveState=${st[0]}\nSubState=${st[1]}\nMainPID=${st[2]}`;
  }).join('\n\n') + '\n';
}
function makeMonitor() {
  const state = { showImpl: async () => ({stdout: showData()}), actionImpl: async () => ({}) };
  const sandbox = {
    console: {warn(){}}, Date, setTimeout, clearTimeout, Promise, Error, Object, Array, String, Number, Math, JSON,
    unitMap, APPS_LIST, APP_BY_KEY, _snapCache: {at:0}, stTouch(){},
    screenStatus: () => ({known:true,running:true}),
    execFileP: async (...args) => {
      const argv = args[1];
      if (argv[0] === 'show') return state.showImpl(args);
      return state.actionImpl(...args);
    },
  };
  vm.createContext(sandbox);
  vm.runInContext(block, sandbox);
  sandbox.execImpl = state;
  return {state, api: sandbox.__state};
}
(async () => {
  const {state, api} = makeMonitor();
  const apps = (list) => list.filter(x => unitMap.has(x.key));
  // success
  await api.refreshUnits(true);
  let list = apps(api.svcList());
  for (const it of list) { assert.equal(it.known, true); assert.equal(it.running, true); }
  let before = api.getCache().successAt;
  // first failure is unknown, not a guessed stopped state
  state.showImpl = async () => { throw new Error('timeout'); };
  await api.refreshUnits(true);
  list = apps(api.svcList());
  for (const it of list) { assert.equal(it.known, false); assert.equal(it.stale, true); assert.equal(it.lastKnown, true); assert.equal(it.lastRunning, true); }
  assert.equal(api.getCache().successAt, before, 'failure must not update last success time');
  assert.equal(api.getCache().ok, false);
  // recovery
  state.showImpl = async () => ({stdout: showData({astr:['inactive','dead','0']})});
  await api.refreshUnits(true);
  list = apps(api.svcList());
  assert.equal(list.find(x=>x.key==='astr').known, true);
  assert.equal(list.find(x=>x.key==='astr').running, false);
  // incomplete result is failure and keeps prior success timestamp
  before = api.getCache().successAt;
  state.showImpl = async () => ({stdout: 'Id=cannon-astr.service\nActiveState=active\nSubState=running\nMainPID=1\n'});
  await api.refreshUnits(true);
  assert.equal(api.getCache().ok, false);
  assert.equal(api.getCache().successAt, before);
  for (const it of apps(api.svcList())) assert.equal(it.known, false);
  // first failure on a fresh monitor
  {
    const fresh = makeMonitor();
    fresh.state.showImpl = async () => { throw new Error('timeout'); };
    await fresh.api.refreshUnits(true);
    for (const it of apps(fresh.api.svcList())) {
      assert.equal(it.known, false); assert.equal(it.lastKnown, false); assert.equal(it.stale, false);
    }
  }
  // POST failure: svcAction rejects and state remains/refresh is not a success
  {
    const m = makeMonitor();
    await m.api.refreshUnits(true);
    m.state.actionImpl = async () => { throw new Error('systemctl action failed'); };
    let rejected = false;
    try { await m.api.svcAction('astr','stop'); } catch (e) { rejected = true; }
    assert.equal(rejected, true);
    assert.equal(m.api.svcStatus(APP_BY_KEY.get('astr')).known, true);
  }
  // a pre-action query finishing after the action must not overwrite the post-action result
  {
    const m = makeMonitor();
    await m.api.refreshUnits(true);
    let releaseOld;
    let showCalls = 0;
    m.state.showImpl = () => {
      showCalls += 1;
      if (showCalls === 1) return new Promise(resolve => { releaseOld = () => resolve({stdout: showData()}); });
      return Promise.resolve({stdout: showData({astr:['inactive','dead','0']})});
    };
    const oldQuery = m.api.refreshUnits(true);
    setTimeout(() => releaseOld && releaseOld(), 10);
    m.state.actionImpl = async () => ({});
    await m.api.svcAction('astr','stop');
    await oldQuery;
    const st = m.api.svcStatus(APP_BY_KEY.get('astr'));
    assert.equal(st.known, true);
    assert.equal(st.running, false);
  }
  console.log('panel-state synthetic tests ok');
})().catch(e => { console.error(e); process.exit(1); });
