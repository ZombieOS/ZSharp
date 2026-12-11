# Multiplayer Relay

Flip a single shared beacon between blue and amber. The host tracks the color
and sends it to everyone, including late joiners. The test works with mouse,
touch, or a Quest controller.

## Test with one network

1. Open `Multiplayer-Relay.zgame` on both devices. On Android or Quest,
   choose **Open .zapp or .zgame** in the Z# player.
2. On the computer, press **Host**. The default port is TCP 27035. Allow the
   game's incoming connection if your computer's firewall asks.
3. On the phone or headset, use the keypad to enter the computer's LAN IPv4
   address, such as 192.168.1.20. On Windows, `ipconfig` shows the IPv4
   address for the active Wi-Fi or Ethernet connection. Press **Join**.
4. Press **Flip** on each device in turn. Both should show the same color
   after each press. The host also shows how many clients are connected.

**Edit Port** switches the keypad to the port field. Press **Clear** to
replace the current value, then enter the new one and select **Edit Address**
to return. Use the same port on the host and clients.

## Test across two networks with an invite

Online mode uses a TLS relay both devices can reach. The devices connect out
to that relay, so the player hosting the room can use a normal home or mobile
network without setting up port forwarding.

1. Start the Z# relay on a server reachable by both devices. The relay tool
   and TLS setup are documented in the repository's multiplayer guide.
2. Edit `Client/RelayConfig.zsharp`. Set `RelayAddress` to the relay's DNS
   name or IP address, `RelayPort` to its TCP port (8443 by default), and
   `RelayPin` to the 64-character SHA-256 fingerprint of its leaf certificate
   in hex. Remove the colons if your certificate tool prints them.
3. Rebuild the game package using the command below and open the same build
   on both devices. Keep LAN selected for direct connections. Select
   **Mode LAN** to switch to **Mode Online**.
4. On one device, press **Host** and wait until its 16-digit code appears next
   to **Share**. Give that code to the person joining. On the other device,
   enter the code with the keypad, including any leading zeroes, and press
   **Join**.
5. Use **Flip** from both devices to verify that the beacon stays in sync.
   Use **Leave** before switching modes or opening a new room.

The sample ships with an empty relay address and pin. With that configuration,
it still works in LAN mode and reports **Relay not configured** in online mode.
If the relay's leaf certificate changes, update the pin and rebuild the package.

## Headless direct host

Open a terminal in this folder and run:

```powershell
zsharp run Server.zsharp --headless
```

The server listens on TCP 27035 and supports up to eight remote players.
Edit `Port` or `MaxPeers` in `Server.zsharp` to change these defaults. Leave that
terminal open while clients select **Join**, then press Ctrl+C to stop it.
The server and the graphical game both use `Client/Protocol.zsharp`.

To build the game package from source with the Gen 2 CLI, run
`zsharp package game Client Multiplayer-Relay` from this folder. The package
is created at `Client/Packages/Multiplayer-Relay.zgame`.
