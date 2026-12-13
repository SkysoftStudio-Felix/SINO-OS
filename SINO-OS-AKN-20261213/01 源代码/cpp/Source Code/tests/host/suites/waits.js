/* Focused probes; legacy full suites belong to their functional owners. */
const assert = require('node:assert/strict');
const {checkedProbe, pipeModes, quietShell} = require('../../support/wait-probes');
async function pipes(api) {
    await pipeModes(api, ['read-wake', 'write-wake', 'read-eof', 'write-closed', 'read-timeout',
        'contended-read', 'local-close', 'unmap', 'wire']);
    await checkedProbe(api, 'blocked process timeout releases pipe', 'pipetest', 'block-release',
        /PIPE BLOCK CHILD ENTER[\s\S]*PIPE BLOCK RELEASE PASS/);
}
async function completion(api) {
    for (const mode of ['exit', 'run-exit', 'run-timeout', 'timeout', 'multi-cancel', 'local-close', 'unmap', 'wire'])
        await checkedProbe(api, mode, 'comptest', 'w:' + mode, /COMPLETION BLOCK PASS/);
}
async function terminal(api) {
    for (const mode of ['raw', 'canonical', 'eof', 'hangup', 'controller', 'timeout', 'foreground',
        'snapshot', 'unmap', 'local-close', 'wire'])
        await checkedProbe(api, mode, 'termtest', 'b:' + mode, /TERMINAL BLOCK PASS/);
}
async function shell(api) {
    await checkedProbe(api, 'headless Shell result wait', 'brokerqa', 'shell-wait', /SHELL SLEEP PASS/, {
        async observe(context, log) {
            await quietShell(context, log);
            await context.until(() => log().includes('SHELL PASS'), 'Shell regains foreground');
            const echoLog = log().split('SHELL PASS', 1)[0];
            const updates = [...echoLog.matchAll(/PROCESS foreground (gsh|gcmd)\.snx pid=(0x[0-9A-F]{8}) reclaim=(0x[0-9A-F]{8})\n/g)];
            assert.deepEqual(updates.map(([, name, , score]) => [name, Number(score)]),
                [['gsh', 0], ['gsh', 200], ['gcmd', 0], ['gsh', 0]]);
            assert.equal(new Set(updates.filter(([, name]) => name === 'gsh').map(([, , pid]) => pid)).size, 1);
            const shellPid = updates[0][2];
            const commandPid = updates[2][2];
            assert.deepEqual([...echoLog.matchAll(/PROCESS group pid=(0x[0-9A-F]{8}) id=(0x[0-9A-F]{8})\n/g)]
                .map(([, pid, group]) => [pid, group]), [[commandPid, shellPid]],
                'each session root starts a group and the command inherits the shell group');
            await quietShell(context, log, {
                waiting: 'SHELL SLEEP WAIT', resumed: 'SHELL SLEEP WAKE', reportKey: 'sleepWait'
            });
        }
    });
    await checkedProbe(api, 'headless Shell broker failure', 'brokerqa', 'shell-error', /SHELL PASS/);
    await checkedProbe(api, 'SDK terminal read wait', 'termtest', 'b:sdk-read', /TERMINAL BLOCK PASS/);
    await checkedProbe(api, 'thread slot reuse', 'poltest', 'paging-a', /PAGING STRICT A PASS/, {strict:true});
    await checkedProbe(api, 'Shell broker wait interrupted by hangup', 'brokerqa', 'shell-hangup', /SHELL WAIT HANGUP PASS/);
}
module.exports = {pipes, completion, terminal, shell};
