# Wild Healer's Charm Inventory 1.1.3: release texts

## Test build 1.1.3-dev-1 (not released)

```
**Wild Healer's Charm Inventory 1.1.3-dev-1**

**New**

* starting_charms setting: a new character's first game moves the charms of the normal inventory into the charm inventory, where they fit. For mods that give a starting charm. On by default.
```

## Patch notes

```
**Wild Healer's Charm Inventory 1.1.3**

**New**

* The button and panel are now made with the D2R GUI library, shared with the other wild-healer plugins. They look the same as before.
* The Open/close charms key binding has a new id: a key set for it before must be set again.

**Fixed**

* Charms in the normal inventory no longer give their bonuses while a game loads, which could slow mana regeneration and break leech until they were moved.
```

## Patch notes 1.1.2

```
**Wild Healer's Charm Inventory 1.1.2**

**New**

* inventory_charms setting: when on, charms in the normal inventory give their bonuses too. Off by default.
```

## Patch notes 1.1.1

```
**Wild Healer's Charm Inventory 1.1.1**

**New**

* I Hate TOMLs support: enabled, columns and rows can be changed in game and apply at once.
* enabled off hides the button and the panel, and charms in the normal inventory give their bonuses again.
* A columns or rows change that would leave charms out of the charm inventory is refused.
* The download is now wild-healers-charm-inventory.zip, without the version in its name.
```

## Patch notes 1.1.0

```
**Wild Healer's Charm Inventory 1.1.0**

**New**

* columns and rows settings: set the charm inventory's size, from 1x1 up to 10x12 (default 10x4).

**Fixed**

* Charms in the normal inventory no longer give their bonuses when Charm Dedup is also loaded.
```

## Patch notes 1.0.3

```
**Wild Healer's Charm Inventory 1.0.3**

**New**

* Charms in the normal inventory no longer give their bonuses: only the charm inventory's do.
* The charm inventory holds one of each unique charm: a second copy is refused, except when swapped with the first.
```

## Patch notes 1.0.2

```
**Wild Healer's Charm Inventory 1.0.2**

**Fixed**

* Elastic's antivirus no longer flags the DLL: the panel's art is built into the code, and the DLL is a quarter of the size.
```

## Patch notes 1.0.0

```
**Wild Healer's Charm Inventory 1.0.0**

**New**

* A 10x4 charm inventory on Player Page Host's player page. Only charms go in, and they give their bonuses.
* A game-style left panel with plain stone and the charm grid.
* A charm button on the inventory's left edge, under Grail On!'s grail button.
* Open/close charms action in the game's Controls menu, unbound by default.
* charms console command: opens or closes the charm inventory.
* The panel keeps the vanilla position when a mod moves the left panel anchor.
```

## GitHub release

- Tag: `wild-healers-charm-inventory-v1.1.3`
- Title: `Wild Healer's Charm Inventory 1.1.3`
- Asset: `wild-healers-charm-inventory.zip`

Body:

```markdown
**Wild Healer's Charm Inventory** 1.1.3: a charm inventory (10x4 by default) on Player Page Host's player page.

### Features
- 10x4 cells by default, the size of the inventory's grid, or any size up to 10x12 with the `columns` and `rows` settings. Only charms go in, one of each unique charm (a second copy can only be swapped with the first), and only these charms give their bonuses: charms in the normal inventory don't, unless the inventory_charms setting is on (Charm Dedup works alongside).
- A game-style left panel: "Charms" title, plain stone and the grid.
- Opens from the charm button on the inventory's left edge (under Grail On!'s grail button), from the "Open/close charms" action of the Controls menu (no key by default), or with the `charms` console command.
- Ctrl+click moves charms between the inventory and the open panel.
- I Hate TOMLs support: every setting can be changed in game and applies at once.
- Fixed at the vanilla left panel position, so mods that move the left panel anchor don't carry it off screen.

### Requirements
- D2RLoader 1.3.1 or later.
- Player Page Host (`aaa-player-page-host`).

### Install
Load `wild-healers-charm-inventory.zip` in D2RMM next to Player Page Host, or copy `wild-healers-charm-inventory.dll` to `<game>/d2rloader/plugins/`. Settings are in `d2rloader/config/wild-healers-charm-inventory.toml`, written on first launch, or in I Hate TOMLs.
```

## D2RLoader Hub

Name: `Wild Healer's Charm Inventory`

Summary:

> A charm inventory (10x4 by default, up to 10x12) in a game-style panel, on Player Page Host's player page, opened from a button beside the inventory or a key.

Description: the GitHub release body above.
