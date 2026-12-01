# GameModeSwitcher for Bedrock

A [LeviLamina](https://github.com/LiteLDev/LeviLamina) client mod that brings Java Edition's **F3 + F4 game mode switcher** to Minecraft Bedrock on Windows, with the same look and controls.

Built for **LeviLamina 26.60.10**, which targets the **Minecraft 1.26.60.x** Windows client.

## How to use

1. Hold **F3**.
2. Press **F4** to open the switcher. Press **F4** again to go to the next mode: Creative → Survival → Adventure → Spectator.
3. Let go of **F3** to switch to the selected mode.

Press **Esc** to close it without switching. It opens on your previous game mode, like Java, so a quick F3 + F4 flips between your last two modes.

You need permission to use `/gamemode` (cheats on, or operator on a server). Without it the switcher doesn't open and shows Java's "no permission" message in chat.

## Works with other F3 features

F3 on its own still does whatever it did before, such as opening a debug screen from another mod. That happens when you let go of F3, the same as Java, and not when you use F3 + F4. Other F3 shortcuts (like F3 + G or F3 + B from other mods) keep working.

Don't install it together with another mod that also uses F3 + F4 (for example BetterF3-Bedrock), or both would react.

## Install

With LeviLauncher, find **GameModeSwitcher** in the mod list and install it into an instance with LeviLamina 26.60.10 or later (26.60.x).

With lip:

```bash
lip install github.com/rossfork7-glitch/gamemode-switcher-bedrock
```

Or by hand: download `gamemode-switcher-bedrock-client-windows-x64.zip` from the [releases](https://github.com/rossfork7-glitch/gamemode-switcher-bedrock/releases) and copy its `GameModeSwitcher` folder into the instance's `mods/` folder. The log should say `Ready: hold F3 and press F4 to switch game mode`.

## Build

On Windows, install [xmake](https://xmake.io) and LLVM (clang-cl), then run:

```bash
xmake repo -u
```

```bash
xmake f -y -p windows -a x64 -m release --target_type=client
```

```bash
xmake
```

The mod is written to `bin/GameModeSwitcher/`. GitHub Actions builds it on every push too.

## How it works

- **Keys** come from LeviLamina's `KeyInputEvent`, at the highest priority. F3 is held back from the game while it's down and replayed when you let go if you didn't press F4, or straight away if you press any other key.
- **The panel** is drawn on top of the HUD (`AfterUIRenderEvent`) with the game's own UI renderer, using Java's layout and colours rebuilt from rectangles. The icons are real items drawn by the game's item renderer.
- **Switching** sends `/gamemode <mode>` to the server, as Java does.

## Credits

Thanks to [BetterF3-Bedrock](https://github.com/ch1-k-mc/BetterF3-Bedrock) and [ImmersiveHotbar](https://github.com/sh-ayu/ImmersiveHotbar) (both MIT) for showing how to send commands and draw items from a LeviLamina client mod.

## License

CC0-1.0
