# Defogger

A [tinkerglass](https://tinkerglass.org) mod for DJI Goggles 3 that turns DJI's defogging on by itself when the goggles are switched on.

Defogging runs the goggles' fan at high speed so the lenses stay clear. DJI has a switch for it in the menu, but it has to be turned on again after every start. This mod does that for you.

| When the goggles start | |
| --- | --- |
| **Always on** (default) | defogging turns on at every start |
| **Last setting** | defogging is as you left it when you last used the goggles |
| **Stock** | as DJI does it: the mod does nothing |

Choose it on the mod's page in the tinkerglass menu or in the web app. It applies at once, without a restart.

**Off when taken off** (default: on): defogging turns off when you take the goggles off and on again when you put them back on, if it was on. If you turned it off by hand it stays off. The mod only uses DJI's defogging switch, so the fan still runs when DJI needs it for cooling.

## Good to know

- Defogging turns on about five seconds after DJI's UI is up.
- You can still use DJI's own switch. Turn defogging off by hand and it stays off until the goggles are next switched on.
- With defogging on, the fan is louder and the battery lasts a little less.
- The mod uses DJI's own switch, as the menu does. It does not set fan speeds and does not change DJI's temperature protection.
- If DJI's switch does not react, the mod stops after three tries and says so on its page. If DJI's UI stops while the mod turns defogging on, the mod does not try again until the next start, and after a second time not until you choose the setting again.
- It writes only two small files, under `/data/tinkerglass`: what defogging was last set to, and its status.

## Development

With a [tinkerglass](https://github.com/tinkerglass-org/tinkerglass) checkout next to this one, from that checkout:

```sh
pnpm exec tsx --test ../tinkerglass-mod-defogger/test/defogger.test.ts
pnpm tg dev check --dir=../tinkerglass-mod-defogger --target=g3
pnpm tg dev pack --dir=../tinkerglass-mod-defogger
```

## License

AGPL-3.0-or-later
