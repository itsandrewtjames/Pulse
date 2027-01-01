# Pulse regression checklist

Blood 0.0.30 on Linux ARM64. Baseline [0f4e2a0](https://github.com/itsandrewtjames/Pulse/commit/0f4e2a05fe3f672b52b5de6f8692a51927626f7f) passed 1,358 of 1,388 tests. Each link points to the original failure location.

All 30 now pass on Linux ARM64. The full suite passed 1,391 tests with no skips or refusals, including three new tests for desktop switches, quit ranking and the launcher toolbar.

## Search

- [a page of the settings is found with the word settings](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/search/phrases_tests.blood#L123)
- [a row is of the kind that it is called](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/search/filter_tests.blood#L60)
- [a shortcut in use is told by the name of what it opens](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/search/bindings_tests.blood#L231)
- [an address is a web address, another link or a path](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/search/sources_tests.blood#L97)
- [an order does what it says, and not the opposite](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/search/phrases_tests.blood#L114)
- [each side has its command on Linux too](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/search/states_tests.blood#L40)
- [empty query lists every source in its own section, apps first](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/search/palette_tests.blood#L118)
- [sources can be left out of All and still have their mode](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/search/palette_tests.blood#L1125)
- [the icon's menu shows the shortcut that is set](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/search/menus_tests.blood#L22)
- [the palette comes back where it was moved to, whole, on any display](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/search/palette_tests.blood#L1516)
- [what Bloodcast copies is among the copies, but no password and nothing while they are off](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/search/palette_tests.blood#L646)

## Commands

- [a backup made of files gives its snippets, links, notes and commands](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/commands/backups_tests.blood#L42)
- [a link is made from its name and address](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/commands/asking_tests.blood#L260)
- [apps, actions and panes are found by what else people call them, and what is meant most comes first](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/commands/system_tests.blood#L20)
- [names that are one file on the disk are kept apart, and clash with the user's](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/commands/imports_tests.blood#L487)
- [several kinds come in at once, twice makes no difference, and undoing takes all of them back](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/commands/backups_tests.blood#L86)

## Drawing

- [the glass follows its slider, which is saved once](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/drawing/glass_tests.blood#L156)
- [the look on Linux is in the settings file, and only there](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/drawing/glass_tests.blood#L333)
- [the settings window is light or dark after the desktop, unless the user says](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/drawing/glass_tests.blood#L63)

## Settings

- [the paste switch asks macOS first, then turns pasting off and on](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/settings/settings_tests.blood#L70)
- [the search opens as what is chosen, and bubbles are only asked for beside bubbles](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/settings/settings_tests.blood#L361)
- [where no app can have shortcuts, the settings say what to do instead](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/settings/settings_tests.blood#L288)

## App

- [a link opens the palette there](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/app/links_tests.blood#L35)
- [the pill shows only for a newer version, and opens the releases page and nothing GitHub sent](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/app/updates_tests.blood#L82)
- [the user's files are where each system keeps them](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/app/platform_tests.blood#L21)

## Views

- [a folder that shows nothing says why](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/views/walk_tests.blood#L114)
- [examples can be looked through, and one is tried](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/views/examples_tests.blood#L37)
- [examples leave out what this computer cannot do](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/views/examples_tests.blood#L77)
- [the palette shows the notes of a version, and what is there stays when GitHub does not answer](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/views/changelog_tests.blood#L85)
- [what was downloaded last is on top](https://github.com/itsandrewtjames/Pulse/blob/0f4e2a05fe3f672b52b5de6f8692a51927626f7f/tests/unit/views/walk_tests.blood#L184)
