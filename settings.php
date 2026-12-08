<?
// fpp-HinksPixSync settings. Saved to config/plugin.fpp-HinksPixSync.
$playlists = array();
foreach (glob($settings['playlistDirectory'] . '/*.json') as $f) {
    $n = basename($f, '.json');
    $playlists[$n] = $n;
}
ksort($playlists);
$isPlayer = ($settings['fppMode'] == 'player');
?>
<div id="global" class="settings">
<fieldset>
<legend>HinksPix Sync</legend>

<p>Bridges <b>HinksPix</b> SD-card show sync (UDP broadcast, port 47331) and FPP.
This FPP is in <b><?= htmlspecialchars($settings['fppMode']) ?></b> mode, so it
<?= $isPlayer
    ? '<b>acts as the HinksPix Master</b>: HinksPix controllers in <i>Slave</i> mode play along with the playlist below.'
    : '<b>follows a HinksPix Master</b>: when the Master starts item N of its playlist (MAIN.ply), this FPP plays item N of the playlist below.' ?>
</p>

<div class="row"><div class="col-auto">Enable:</div><div class="col-auto">
<? PrintSettingCheckbox("Enable HinksPix Sync", "HinksPixEnable", 1, 0, "1", "0", "fpp-HinksPixSync"); ?>
</div></div>

<div class="row"><div class="col-auto">Playlist:</div><div class="col-auto">
<? PrintSettingSelect("HinksPix Playlist", "HinksPixPlaylist", 0, 0, "", $playlists, "fpp-HinksPixSync"); ?>
</div></div>

<? if (!$isPlayer) { ?>
<div class="row"><div class="col-auto">Pass sync on to other FPP remotes:</div><div class="col-auto">
<? PrintSettingCheckbox("HinksPix Bridge", "HinksPixBridge", 0, 0, "1", "0", "fpp-HinksPixSync"); ?>
</div></div>
<? } ?>

<p class="mt-3"><b>Item numbers</b> count only the playlist's sequences (sequence, or
sequence + media): the first sequence is item 1, matching the first entry of the
HinksPix MAIN.ply. Pauses are skipped, so put the same sequences in the same order.</p>

<? if ($isPlayer) { ?>
<p><b>Timing:</b> a HinksPix Master tells its Slaves which item starts, a few seconds
ahead (its playlist delay, 2 s by default). Put a <b>Pause</b> entry of that length
before each sequence and this FPP announces the sequence when the pause starts, the
same way. A sequence with no pause in front is announced as it starts, so Slaves may
start up to a second late.</p>
<? } else { ?>
<p><b>Timing:</b> the Master announces each item about 2 seconds ahead; this FPP opens
the sequence then and starts it at the announced second. Set this FPP's sequences to
the same frame rate and length as the HinksPix ones.</p>
<? } ?>

<p>Enabling or disabling, or switching FPP between Player and Remote mode, needs an
fppd restart. The playlist can be changed any time.</p>
</fieldset>
</div>
