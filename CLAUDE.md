# BLE project

Small BLE experiment: broadcast custom Manufacturer-Specific Data from one
machine and sniff it from another. Both tools are plain C, talk to the
controller over a raw HCI socket (`AF_BLUETOOTH` / `BTPROTO_HCI`,
`HCI_CHANNEL_USER`), and need root. They take *exclusive* control of `hci0`:
they `HCIDEVDOWN` the adapter, bind the user channel (kicking BlueZ off the
radio), drive raw HCI commands, and hand it back on exit.

## Files

- `scanner.c` — **scanner/sniffer**. Passive LE scan; decodes and prints every
  advertising report (flags, name, TX power, 16-bit service UUIDs, manufacturer
  data, and raw bytes for unknown AD types). Tunables at the top:
  `HCI_DEV_ID`, `SCAN_TYPE` (passive/active), `SCAN_INTERVAL`/`SCAN_WINDOW`.
  Ctrl+C stops it cleanly and returns the adapter to the system.
- `post_adver.c` — **advertiser**. Broadcasts an `ADV_NONCONN_IND` beacon
  carrying a Manufacturer-Specific AD block plus a Complete Local Name. Edit
  `PAYLOAD`, `COMPANY_ID`, `LOCAL_NAME`, `ADV_INTERVAL` at the top. Press Enter
  to stop. (Total adv data is capped at 31 bytes; the mfr block eats
  `4 + PAYLOAD_LEN`.)
- `a.out` — stale build artifact, ignore it; build fresh binaries (below).
- `venv/` — leftover Python 3.14 venv from the old `bleak`/`dbus` prototypes.
  Not used by the C tools.

## Building & running

Build (links libbluetooth just for the `sockaddr_hci` / `BTPROTO_HCI` defs):
```
gcc -Wall scanner.c    -lbluetooth -o scanner
gcc -Wall post_adver.c -lbluetooth -o post_adver
```

Run (both need root for the raw HCI socket):
```
sudo ./scanner       # sniff on one machine/adapter
sudo ./post_adver    # advertise on a *different* one
```

## Critical gotcha #1: scanner needs the Event Mask set

On a raw `HCI_CHANNEL_USER` socket, after `HCI_Reset` the controller's default
Event Mask (`0x00001FFFFFFFFFFF`) has the **LE Meta Event (bit 61) disabled**.
Nothing sets it up for us in user-channel mode, so the controller never delivers
LE Advertising Reports (`0x3E`) and the scanner blocks with zero output even
though devices are clearly advertising. `scanner.c` fixes this by sending
`HCI_Set_Event_Mask` (0x0C01) with bit 61 set (plus `HCI_LE_Set_Event_Mask`
0x2001) right after the reset. Don't remove those calls.

Related: the signal handler uses `sigaction` *without* `SA_RESTART` on purpose,
so the blocking `read()` returns `EINTR` on Ctrl+C and the loop can exit. Plain
`signal()` implies `SA_RESTART` on glibc, which would make `read()` resume and
the program hang.

## Critical gotcha #2: BlueZ D-Bus advertising is broken here

(Historical — why these tools bypass BlueZ entirely.) On this box
(BlueZ 5.86 + kernel 7.0.x, Intel hci0), registering an advertisement through
D-Bus `org.bluez.LEAdvertisingManager1` **always fails** with
`Invalid Parameters (0x0d)`: BlueZ builds the kernel `Add Extended Advertising
Data` (0x0055) mgmt command with a payload 8 bytes longer than its declared
`adv_data_len + scan_rsp_len`, so the kernel rejects it. It's a BlueZ↔kernel ABI
mismatch, not fixable from userspace BlueZ APIs — hence the raw-HCI approach.
The kernel itself is fine: `btmgmt add-adv` and `btmgmt add-ext-adv-params`
+ `add-ext-adv-data` both work.

## Known mismatch (unfixed)

`post_adver.c` writes the manufacturer AD block with AD **type `0xCC`** (see
`le_set_adv_data`), but the real Manufacturer-Specific Data type is `0xFF`. As a
result `scanner.c` prints that block as a generic `AD[0xCC]` line, not as
`mfr data`. Change the `0xCC` to `0xFF` if you want the scanner's manufacturer
decoder to pick it up.

## Debugging tips

- `sudo btmgmt find -l` — quick sanity check that BLE advertisers are in range
  (uses the normal BlueZ stack, so run it when the adapter is *not* held by our
  tools).
- `sudo hciconfig hci0 up` — re-grab the adapter under BlueZ if a tool crashes
  and leaves it down.
- `sudo btmon` (another terminal) — watch live HCI traffic; this is how the
  0x0055 length mismatch and the missing event mask were found.
- `journalctl -u bluetooth` — bluetoothd's own error messages.
- One radio can't sniff its own advertisements — always verify reception from a
  second machine/adapter.
