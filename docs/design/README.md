# Macadamia on Android

Choose **Settings → Interface color**. Mint is the default. A check marks the saved choice. Switching to Amber changes the launcher surfaces, controls, progress and focus color. The [logo](macadamia.svg) stays cream and gold in both palettes. Use the [single-color mark](symbol.svg) for themed icons.

| Mint | Amber |
| --- | --- |
| ![Mint library](mint.png) | ![Amber library](amber.png) |
| ![Interface color in Settings](options.png) | ![Game details](detail.png) |

These screenshots were taken on an AYN Thor running Android 13 at 1920 × 1080. The isolated preview build used fictional titles and original artwork. The production library loads the player's own covers and backgrounds.

## Interaction

- Tap a different cover to preview it, then tap the selected cover to open it. Moving focus with the D-pad previews the game immediately. A opens details, X adds a game and Y opens Settings. Back returns to the selected game.
- Show the game title and support state in text. Keep Play disabled for unsupported games. Mark a selection with a check or switch position. Use an inset outline for focus and a ripple for button presses.
- Let labels wrap, stack actions when space is tight, and allow vertical scrolling. Use a horizontal strip for the covers. Keep the import's Cancel button accessible while progress is shown.

## Shared styles

| Role | Mint | Amber |
| --- | --- | --- |
| Background | #091719 | #1C1512 |
| Surface | #172C30 | #30241F |
| Text | #EDFAFA | #FFF3E2 |
| Secondary | #A8C3C5 | #C6B3A3 |
| Action and focus | #62F1CE | #FFB861 |
| On action | #062723 | #281704 |
| Error | #FFA28F | #FF9886 |

Use 40 sp for the featured title, 28–30 sp for page headings, 19 sp for section headings, 16 sp for actions and 14–15 sp for metadata. Use a 4 dp spacing grid, 8 dp corners, 12–16 dp between actions and 24–40 dp at page edges. Buttons have a minimum height of 48 dp, a 3 dp focus outline and a 3 dp gap. Covers scale from 76 to 124 dp. Use a 42 dp high wordmark and the centered, padded foreground for the launcher.

## Verification

Run `android/gradlew -p android :app:testReleaseUnitTest` with the Android SDK and JDK configured. The appearance test checks the fresh default, both choices, reopening Settings, and 48 dp minimum targets. Secondary text on a solid surface measures 7.83∶1 in Mint and 7.42∶1 in Amber. Action labels measure 11.34∶1 and 10.11∶1 respectively.

On the Thor, the [empty library](empty.png) opened in Mint. The test app kept Amber after a restart and kept Mint after switching back and restarting again. Both choices and their labels fit at [135% system text size](settings-large.png). The original 100% scale was restored. Quickstep reported a Recents activity crash during the font changes.

With four sample games, tapping a cover selected it, tapping again opened details, and Back restored the selection. Switching palettes kept the same cover selected. Unsupported games disabled Play. The sun shadows switch, canceling removal and backing out of the file picker also worked. The [focused cover](focus.png) had a visible outline.

Still to verify on AYN Thor are all physical controller paths, enlarged text on the remaining screens, live package import progress and errors, and launcher masks on light and dark backgrounds.
