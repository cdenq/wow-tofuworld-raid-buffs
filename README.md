# mod-tofu-raid-buffs

Spell scripts for Tofu Worldview's raid-wide group heals and effects. The spell_dbc rows (internal repo, `sql/db_world/tofu_2026_12_19_02_raid_group_effects.sql`) widen each spell's targets to the whole raid; these scripts keep the totals at the stock 5-player level.

- `spell_tofu_divide_heal`: Prayer of Healing, Holy Nova heal, and the Vampiric Embrace group heal. Heals the raid's players; above 5 targets the amount is multiplied by 5 / targets, at 5 or fewer it is the stock amount.
- `spell_tofu_lowest_five_heal`: Tranquility ticks and the Glyph of Rune Tap heal. Heals the 5 lowest-health players of the caster's raid; Rune Tap leaves out the death knight who cast it.
- `spell_tofu_drums_level_limit`: Drums of War, Battle, and Restoration reach the raid but not level 80 and higher, as stock.
- `spell_tofu_cleansing_totem_pick_five` and `spell_tofu_tremor_totem_pick_five`: Cleansing Totem and Tremor Totem pulses reach 5 units of the totem owner's raid; units with something to remove come first, then the lowest health.
- `spell_tofu_anti_magic_zone`: replaces the core `spell_dk_anti_magic_zone`. Every member keeps a shield of the stock size; all shields of one zone also draw from a shared pool of 5 shields.

No conf. Script names are attached by `spell_script_names` rows in the SQL file above.
