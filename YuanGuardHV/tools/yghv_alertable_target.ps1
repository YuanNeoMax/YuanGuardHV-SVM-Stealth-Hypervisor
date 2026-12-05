# ---------------------------------------------------------------------------
# yghv_alertable_target.ps1 -- 9.729
#
# WHY THIS FILE EXISTS
#   The op4 (APC) leg of the injection evidence failed twice with "QUEUED, never
#   ran", and neither failure said anything about op4: a user-mode APC is
#   delivered at the next ALERTABLE wait, and the target thread that was picked
#   had never entered one. A property of the target, not of the primitive.
#
#   Hunting for a thread that happens to be alertable makes the leg flaky by
#   construction -- it depends on what the target was doing at that instant. So
#   this process IS the target: its main thread announces its own tid and then
#   parks in SleepEx(INFINITE, TRUE), which is an alertable wait by definition
#   and lasts until an APC lands.
#
# WHAT IT PRINTS
#   One line, the tid, before parking. The probe reads it and aims the APC at
#   exactly that thread. It must be a SEPARATE PROCESS: the driver refuses to
#   open the caller's own pid on purpose (YGHV_INJ_E_SELF).
#
#   It never exits on its own -- the probe kills it.
# ---------------------------------------------------------------------------
$sig = @'
using System;
using System.Runtime.InteropServices;
public static class YghvAlertable {
    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern uint SleepEx(uint ms, bool alertable);
    [DllImport("kernel32.dll")]
    public static extern int GetCurrentThreadId();
}
'@
Add-Type -TypeDefinition $sig

# Announce before parking: the parent needs the tid, and there is no other
# channel that does not require the parent to guess.
$tid = [YghvAlertable]::GetCurrentThreadId()
[Console]::Out.WriteLine($tid)
[Console]::Out.Flush()

# INFINITE + alertable, IN A LOOP, and the loop is the whole point.
#
# 9.729, two defects in this file, both measured on the machine:
#
#  (a) '[uint32]::MaxValue', NOT 0xFFFFFFFF. PowerShell parses 0xFFFFFFFF as the
#      Int32 -1, and the P/Invoke refuses to narrow -1 into UInt32 -- measured:
#      the target printed its tid and then died on "cannot convert -1 to
#      System.UInt32" instead of parking.
#
#  (b) SLEEPEX RETURNS WHEN THE APC IS DELIVERED. That is what an alertable wait
#      is FOR. The first version parked once and then fell off the end of the
#      script, so the process EXITED at the exact moment the APC arrived -- and
#      the probe's next mem-read got STATUS_INVALID_PARAMETER because the pid was
#      gone. The reading looked like "the APC never ran" when the truth was the
#      opposite: it ran, the wait completed, and the witness died proving it.
#
#      So the wait is a loop: each return means an APC was dispatched, and the
#      thread goes straight back to being alertable. The process stays alive to
#      be observed, which is the only reason it exists.
$deliveries = 0
try {
    while ($true) {
        [void][YghvAlertable]::SleepEx([uint32]::MaxValue, $true)
        $deliveries++
    }
} finally {
    # Only reachable when the probe kills this process.
    [Console]::Error.WriteLine('alertable deliveries: ' + $deliveries)
}
