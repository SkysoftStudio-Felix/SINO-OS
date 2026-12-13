const assert = require('node:assert/strict');
const cases = require('../../support/maintenance-cases.json');
async function run(api) {
    const {check, command, resources, guestLog, gone, until, memory, symbols} = api;
    const work = ['Owner','Vma','Table','Pte','Copy','Reserve','Index','Validate','Rollback','Unmap','Reference'];
    const tail = ['invalidated','lowTurns','highTurns','globalTurns','transactionsDone','cleanupRounds','destroyedPages','releasedLow','releasedHigh','highWhileLow','gateBlocks','cleanupFinished','cleanupAborted','maxWorkStreak','workStreak'];
    const header = require('node:fs').readFileSync(require('node:path').join(__dirname, '../../../src32/mm/maintenance.h'), 'utf8');
    assert(header.includes('sizeof(MaintenanceStats) == 164'), 'maintenance inspection layout');
    assert.deepEqual(header.match(/enum class MaintenanceWork[^\{]*\{([^}]+)}/)[1].split(',').map(x => x.trim()).filter(x => x !== 'Count'), work);
    async function stats() {
        const bytes = await memory(symbols.memory_maintenance_stats, 164);
        const words = Array.from({length:41}, (_, i) => bytes.readUInt32LE(i * 4));
        return {rounds:words[0], maxUnits:words[2], ptes:words[4 + work.length + work.indexOf('Pte')],
            ...Object.fromEntries(tail.map((name, i) => [name, words[4 + 2 * work.length + i]]))};
    }
    for (const item of cases) await check(item.name, async () => {
        const baseline = await resources(), offset = guestLog().length;
        const output = await command('run -s /boot/reclaim.snx budget-' + item.name);
        const pid = Number(output.match(/^Started user process (\d+)\n$/)?.[1]);
        assert(pid, output);
        await until(() => guestLog().slice(offset).includes('BUDGET READY '), 'cache ready');
        const before = await stats();
        const usage = await command('mem');
        const total = Number(usage.match(/\/ (\d+) pages/)?.[1]);
        const low = Number(usage.match(/Low pool: (\d+) free/)?.[1]);
        const high = Number(usage.match(/High pool: (\d+) free/)?.[1]);
        assert(low && high);
        try {
            const lowLimit = item.name === 'fair' ? low + 128 : 0;
            assert.equal(await command(`mmtest-watermark ${lowLimit} ${lowLimit} 0 ${high + 1}`),
                item.name === 'fair' ? '2 1\n' : '0 1\n');
            await until(() => guestLog().slice(offset).includes('BUDGET PASS budget-' + item.name), 'maintenance progress');
            await gone(pid);
            const after = await stats();
            assert(after.rounds > before.rounds);
            assert(after.maxUnits > 0 && after.maxUnits <= 256, 'one shared round budget');
            assert(after.transactionsDone > before.transactionsDone && after.cleanupRounds > before.cleanupRounds, 'purge and teardown use incremental maintenance');
            if (item.name === 'sparse') {
                const ptes = after.ptes - before.ptes;
                assert(ptes >= 4 && ptes < 24576, 'absent tables skip sparse virtual spans');
            }
            if (item.name === 'churn') {
                assert.equal(after.invalidated, before.invalidated, 'other VMA faults never invalidate this candidate');
                assert.match(guestLog().slice(offset), /BUDGET CHURN [1-9]\d*/);
            }
            if (item.name === 'fair') { assert(after.highWhileLow > before.highWhileLow, 'high-pool scan advances while low work is active'); }
            if (item.name === 'invalid') { assert(after.invalidated > before.invalidated, 'invalid candidates rotate instead of pinning the scan'); }
        } finally { await command('mmtest-watermark reset'); }
        await until(async () => JSON.stringify(await resources()) === JSON.stringify(baseline), 'complete resource return');
    });
}
module.exports = {run};
