# Multiplayer Relay

Every player sees the same beacon. Press **Flip** to switch it between blue
and amber. The host owns the color and sends it to everyone.

Start the game on both devices. On one device press **Host**. On the other,
enter the host's IPv4 address with the on-screen keypad and press **Join**.
The default TCP port is 27035. Select **Edit Port** to switch the keypad between
address and port, and **Clear** to replace either value. **Leave** closes the
current connection. Click or tap the buttons, or point a Quest controller and
squeeze its trigger.

For an online invite game, select **Mode LAN** to switch to **Mode Online**.
The player who presses **Host** shares the 16-digit invite shown by the game.
The other player enters all 16 digits and presses **Join**. The package needs
a reachable relay configured in `RelayConfig.zsharp` for online play.
