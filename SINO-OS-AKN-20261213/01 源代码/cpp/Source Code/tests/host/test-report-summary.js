const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const {spawnSync} = require('node:child_process');
const {analyze} = require('./test-summary');
const {select} = require('../support/regression-selection');
const group = process.argv[2] === '--group' && process.argv.length === 4 ? process.argv[3] : 'all';
assert(['all','contracts','selections','io'].includes(group), 'Unknown report test group');
const catalog = require('../support/regression-catalog');
const fixture = (suite = 'core') => {
    const suites = select(suite).map(name => ({name, result:'PASS', checks:catalog[name].checks,
        caseIds:catalog[name].cases.map(item => item.id),
        ...(name === 'runner-rejects-failure' ? {expectedFailure:true} : {})}));
    const total = suites.reduce((n, item) => n + item.checks, 0);
    return {version:4, suite, plannedCases:total, result:'PASS', finishedAt:'2026-11-05T00:00:00Z',
        build:{sourceSha256:'a'.repeat(64), isoSha256:'b'.repeat(64), kernelSha256:'c'.repeat(64)},
        suites, summary:{passed:suites.length, failed:0, notRun:0, checks:total}};
};
let checks = 0;
function check(ok) { assert(ok); checks++; }
if (group === 'all' || group === 'contracts') {
check(analyze(fixture()).passed);
for (const alter of [
    r => {r.result = 'FAIL';}, r => {r.version = 2;}, r => {delete r.finishedAt;},
    r => {r.suites.pop();}, r => {r.suites[1] = r.suites[0];},
    r => {r.suites[0].result = 'RUNNING';}, r => {r.suites[0].result = 'NOT-RUN';},
    r => {r.suites[0].checks = 0;}, r => {r.suites[0].checks = '1';},
    r => {r.summary.checks++;}, r => {delete r.summary;}, r => {delete r.build;},
    r => {r.identityError = 'changed';}, r => {r.error = 'failed';},
    r => {r.suites[0].error = 'failed';}, r => {r.suites.find(item => item.name === 'runner-rejects-failure').expectedFailure = false;}
]) { const r = fixture(); alter(r); check(!analyze(r).passed); }
check(!analyze({version:1, result:'FAIL', stage:'build', suites:[], testsExecuted:false}).passed);
}
if (group === 'all' || group === 'selections') {
for (const suite of ['persistence', 'shell-waits']) check(analyze(fixture(suite)).passed);
const wrongSelection = fixture('persistence'); wrongSelection.suite = 'shell-waits';
check(!analyze(wrongSelection).passed);
const unknownSelection = fixture(); unknownSelection.suite = 'terminal-gui';
check(!analyze(unknownSelection).passed);
}
if (group === 'all' || group === 'io') {
const folder = fs.mkdtempSync(path.join(os.tmpdir(), 'sino-summary-'));
try {
    const file = path.join(folder, 'regression-report.json');
    const invoke = () => spawnSync(process.execPath, [path.join(__dirname, 'test-summary.js'), folder],
        {encoding:'utf8', windowsHide:true});
    fs.writeFileSync(file, '\uFEFF' + JSON.stringify(fixture()));
    let run = invoke(); check(run.status === 0 && run.stdout.includes(select('core').length + '/' + select('core').length + ' groups'));
    fs.writeFileSync(file, '{invalid'); run = invoke();
    check(run.status === 1 && run.stderr.includes('FAIL summary:'));
    fs.unlinkSync(file); run = invoke(); check(run.status === 1);
    const report = fixture(); report.result = 'FAIL';
    const failed = report.suites.find(item => item.name === 'files');
    failed.result = 'FAIL'; failed.checks = 0;
    const passed = report.suites.length - 1;
    report.summary = {passed, failed:1, notRun:0, checks:report.suites.filter(item => item.result === 'PASS').reduce((n,item) => n+item.checks,0)};
    fs.writeFileSync(file, JSON.stringify(report));
    fs.mkdirSync(path.join(folder, 'files'));
    fs.writeFileSync(path.join(folder, 'files/shell-report.json'), JSON.stringify({error:'wrong output',
        cases:[{name:'range read', result:'FAIL', error:'expected 3, got 2'}]}));
    run = invoke(); check(run.status === 1 && run.stdout.includes('CASE range read: expected 3, got 2'));
    fs.unlinkSync(path.join(folder, 'files/shell-report.json'));
    fs.rmdirSync(path.join(folder, 'files'));
    fs.unlinkSync(file);
    const specialty = path.join(folder, 'specialty-report.json');
    const invokeFile = () => spawnSync(process.execPath,
        [path.join(__dirname, 'test-summary.js'), '--report', specialty], {encoding:'utf8', windowsHide:true});
    const save = value => fs.writeFileSync(specialty, '\uFEFF' + JSON.stringify(value));
    const one = () => ({result:'PASS', checks:1, cases:[{id:'specialty.one', result:'PASS', output:'PRIVATE_SUCCESS_OUTPUT'}]});
    save(one()); run = invokeFile();
    check(run.status === 0 && run.stdout.includes('1/1 cases') && !run.stdout.includes('PRIVATE_SUCCESS_OUTPUT'));
    const failedCases = one();
    failedCases.cases = Array.from({length:5}, (_, i) => ({id:'failed.' + i, result:'FAIL', error:'x'.repeat(1000)}));
    failedCases.checks = 5; save(failedCases); run = invokeFile();
    check(run.status === 1 && (run.stdout.match(/  CASE /g) || []).length === 3 && !run.stdout.includes('x'.repeat(361)));
    check([{}, {result:'PASS', cases:[]}, {result:'PASS', cases:[null]}].every(value => {
        save(value); return invokeFile().status === 1;
    }));
    check([['same','same'], ['']].every(ids => {
        save({result:'PASS', cases:ids.map(id => ({id, result:'PASS'}))}); return invokeFile().status === 1;
    }));
    check(['FAIL', 'RUNNING', undefined].every(result => {
        save({...one(), result}); return invokeFile().status === 1;
    }));
    save({...one(), checks:2}); run = invokeFile();
    check(run.status === 1 && run.stdout.includes('count mismatch'));
    const contract = {goalSatisfied:true, checks:[{id:'contract.one', result:'PASS'}]};
    save(contract); const validContract = invokeFile();
    save({...contract, goalSatisfied:false});
    check(validContract.status === 0 && invokeFile().status === 1);
    fs.writeFileSync(specialty, '{invalid'); const invalidFile = invokeFile();
    fs.unlinkSync(specialty);
    // A missing exact report must not fall back to another successful report.
    fs.writeFileSync(file, JSON.stringify(fixture()));
    check(invalidFile.status === 1 && invokeFile().status === 1);
    fs.unlinkSync(file);
} finally { fs.rmdirSync(folder); }
}
console.log(`SUMMARY TEST PASS: ${checks} checks`);
