# Phone apps reaching the display (2026-12-22)

**Finding:** with wireless Android Auto, the phone's Wi-Fi link to the display belongs to Android
Auto alone. Other apps can't use it, so a music app on the phone can't reach the display's media
server (MiniDLNA, `http://192.168.50.1:8200`) the normal way.

**Fix:** an app can **request the display's network itself**, with a `WifiNetworkSpecifier` naming
its SSID and key. Android then gives the app the connection Android Auto already holds, with no
second connection and no hotspot.

Tested with a small test app (not in this repo) on a Pixel 10a, Android 17:

| Test | Result |
|---|---|
| Plain fetch from the app | Fails: goes out over the default network (home Wi-Fi or mobile data) |
| Networks visible to the app | Android Auto's link isn't listed at all |
| `requestNetwork` with a `WifiNetworkSpecifier` for the display's SSID | **OK in 28 ms**, address 192.168.50.10 (Android Auto's own) |
| `bindProcessToNetwork` on that network, then a plain fetch | **OK in 15 ms** |

Notes:

- **Discovery is misleading.** SSDP searches *do* reach the display over Android Auto's link,
  because a multicast send goes out on every interface. The follow-up HTTP fetch is what fails. So
  a UPnP app "sees" nothing and gives no error.
- **Approval dialog:** Android asks the user to allow the connection the first time (and possibly
  on each request). `CompanionDeviceManager` association can make this automatic.
- **The phone stays on home Wi-Fi** alongside Android Auto's link (Pixel STA+STA), so the default
  network may be home Wi-Fi rather than mobile data.
- **What doesn't work:**
  - the phone's hotspot works, but costs battery on a phone already struggling on wireless charging
  - turning off mobile data changes nothing: the link stays Android Auto's alone

**Use:** a phone music app shown in Android Auto (e.g. Minstrel, open source) needs one change:
request the display's network and route its library traffic through it. The same link can later
carry commands for board-side playback, with the app as a remote control inside Android Auto.

## Update 2026-12-22: the request takes the link from Android Auto

Later testing overturned the result above. With Android Auto settled and the
phone's hotspot off, both requests (name only, and name plus BSSID as Android
Auto makes it) dropped the Android Auto session the moment they were made; the
phone reconnected within about a second, and again some seconds later. The
earlier "OK" runs had drops too, which were put down to other causes at the
time. A Minstrel fork using the request (tools/third_party/src/minstrel, branch
head-unit-network) showed the same: Android Auto restarts and the request ends
"Couldn't connect".

Android serves one app-requested Wi-Fi network at a time, and a second app's
request replaces Android Auto's rather than sharing it. So an ordinary app
can't reach the display over Android Auto's Wi-Fi without breaking Android
Auto. Routes that remain: the board plays the files itself, with a phone app
inside Android Auto acting only as a remote over Bluetooth; or the phone's
hotspot (rejected for battery).
