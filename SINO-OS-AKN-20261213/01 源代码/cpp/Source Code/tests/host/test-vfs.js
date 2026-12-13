const fs = require('node:fs'), path = require('node:path'), assert = require('node:assert/strict');
const {execFileSync} = require('node:child_process');
const {tool} = require('../../tools/host-tools');
const groups = {
    reference: ['aliases', 'lifetime', 'failure', 'exhaustion', 'observation', 'guard-change'],
    path: ['components', 'mounts', 'names', 'failure'],
    range: ['large-offset', 'bounds', 'errors', 'mutations', 'publish-identity', 'publish-open-target'],
    authority: ['superuser', 'delegation', 'layers'],
    prepare: ['before-effects', 'revalidate', 'output-contract'],
    cleanup: ['logical-close', 'budget', 'failure'],
    dirabi: ['layout', 'paging', 'mutations'],
    sdk: ['versions', 'names', 'ranges', 'identity', 'stage-token'],
    client: ['longnames', 'completion', 'failure']
};
const group = process.argv[2];
assert(Object.hasOwn(groups, group), 'Select one VFS group: ' + Object.keys(groups).join(', '));
const names = groups[group].map(name => `vfs.${group}.${name}`);
if (process.argv.length === 4 && process.argv[3] === '--list') {
    console.log(names.join('\n') + `\n${names.length} cases`);
} else {
    assert.equal(process.argv.length, 3, 'Only a group and optional --list are accepted');
    const root = path.resolve(__dirname, '../../..');
    const runs = path.join(root, 'Build Output/dev/runs');
    fs.mkdirSync(runs, {recursive:true});
    const directory = fs.mkdtempSync(path.join(runs, 'vfs-' + group + '-'));
    const exe = path.join(directory, 'vfs.exe');
    const report = {result:'FAIL', group, cases:[]};
    try {
        const sourceName = {reference:'references', path:'paths', range:'ranges'}[group] || group;
        const units = ['mount', 'node', 'path', 'observation', 'io'];
        if (['authority', 'prepare', 'cleanup', 'dirabi', 'sdk', 'client'].includes(group)) { units.push('authority'); }
        if (['prepare', 'cleanup', 'dirabi', 'sdk', 'client'].includes(group)) { units.push('request', 'directory'); }
        if (['cleanup', 'sdk', 'client'].includes(group)) { units.push('open_file'); }
        if (['sdk', 'client'].includes(group)) { units.push('abi'); }
        if (['dirabi', 'sdk', 'client'].includes(group)) {
            const layout = execFileSync(tool('g++'), ['-std=c++17', '-Wall', '-Wextra', '-Werror',
                '-Wno-missing-field-initializers', '-fno-exceptions', '-fno-rtti',
                '-m32', '-march=i386', '-ffreestanding', '-fno-builtin', '-c',
                path.join(__dirname, 'vfs/test-' + group + '-layout.cpp'), '-o', path.join(directory, 'layout-i386.o')],
                {encoding:'utf8', windowsHide:true, timeout:30000});
            fs.writeFileSync(path.join(directory, 'layout-build.log'), layout);
        }
        const sources = units.map(name =>
            path.join(root, 'Source Code/src32/vfs', name + '.cpp'));
        const output = execFileSync(tool('g++'), ['-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror',
            '-Wno-missing-field-initializers', '-fno-exceptions', '-fno-rtti',
            path.join(__dirname, 'vfs/test-' + sourceName + '.cpp'), ...sources, '-o', exe],
            {encoding:'utf8', windowsHide:true, timeout:30000});
        fs.writeFileSync(path.join(directory, 'build.log'), output);
        const result = execFileSync(exe, [], {encoding:'utf8', windowsHide:true, timeout:10000});
        fs.writeFileSync(path.join(directory, 'output.log'), result);
        const ids = result.trim().split(/\r?\n/).map(line => {
            assert(line.startsWith('PASS ')); return line.slice(5);
        });
        assert.deepEqual(ids, names);
        report.cases = ids.map(id => ({id, result:'PASS'})); report.result = 'PASS';
        console.log(`PASS VFS ${group}: ${names.length} cases`);
    } catch (error) {
        report.error = error.stack;
        fs.writeFileSync(path.join(directory, 'failure.log'), String(error.stderr || error.stack));
        console.error('FAIL VFS ' + group + '; see failure.log'); process.exitCode = 1;
    } finally {
        fs.writeFileSync(path.join(directory, group + '-report.json'), JSON.stringify(report, null, 2));
        console.log('Report: ' + directory);
    }
}
