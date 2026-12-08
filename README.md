# fpp-HinksPixSync

An FPP plugin that bridges **HinksPix SD-card show sync** and FPP, built the way
[fpp-LoRa](https://github.com/FalconChristmas/fpp-LoRa) bridges MultiSync over radio.

- **FPP in Remote mode** follows a HinksPix in *Master* mode: when the Master starts
  item N of its playlist, FPP plays item N of a chosen FPP playlist, starting on the
  same second. It can also pass that on to other FPP remotes over MultiSync.
- **FPP in Player mode** acts as the HinksPix *Master*: HinksPix controllers in
  *Slave* mode play along with a chosen FPP playlist.

Settings: **Content Setup > HinksPix Sync** (enable, playlist, and in Remote mode
whether to pass sync on). Enabling it, or switching FPP's mode, needs an fppd restart.

## Matching the playlists

A HinksPix plays `MAIN.ply` from its SD card, for example:

```json
[{"H":"HINKS.hseq","A":"NONE","D":2},{"H":"HINKS20.hseq","A":"NONE","D":2}]
```

`H` is the sequence, `A` the audio and `D` the delay in seconds before it. Item numbers count from the
first entry. On the FPP side, item N is the N-th **sequence** entry of the chosen
playlist (sequence, or sequence + media); pauses are not counted. Use the same
sequences in the same order, at the same frame rate.

As Master, put a **Pause** entry of the HinksPix delay (2 s) before each sequence:
FPP then announces each sequence when its pause starts, the same way a HinksPix
Master does. Without a pause, a sequence is announced as it starts and Slaves may
start up to a second late.

## The HinksPix sync packet

Found by capturing a HinksPix Pro (Master mode) on the network. Two 18-byte UDP
broadcasts to port **47331** (from a random source port) before each playlist item:
packet A as the delay before the item begins, and packet B at the next whole second.
Nothing is sent while a sequence plays.

| Bytes | Meaning |
|---|---|
| 0–3 | `11 11 11 11` marker |
| 4–7 | Seconds since midnight, u32 little-endian (the Master's clock) |
| 8–11 | Fraction of that second, about 1/100 s, u32 little-endian; 0 in packet B |
| 12, 13, 14 | Hour, minute, second |
| 15 | Day of week, 1 = Sunday … 7 = Saturday |
| 16 | Second (0–59) at which the item starts |
| 17 | Playlist item to start, 0 = first |

Example with a 10 s item 0 and a 20 s item 1, each with a 2 s delay. The packets come
12 s and 22 s apart:

```
11111111 6a980000 03000000 0a 32 12 06 14 01   10:50:18 Fri: item 1 starts at :20
11111111 6b980000 00000000 0a 32 13 06 14 01   10:50:19 (on the second): same
11111111 80980000 03000000 0a 32 28 06 2a 00   10:50:40: item 0 starts at :42
```

Not yet confirmed: the exact unit of bytes 8–11, and how a Slave treats a start
second that has already passed.

## Build

`scripts/fpp_install.sh` runs `make` against `/opt/fpp/src` (FPP 10.x).
