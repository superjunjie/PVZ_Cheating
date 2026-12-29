> For educational and study purposes only

Written in QT, the code is simple and easy to understand. You can directly download and compile it, or directly download `release.zip` from the `release` section and run **pvz_cheating.exe** within it.

Currently supported features:
- Modify sunlight
- Scheduled sunlight modification
- No cooldown (the button text changes and its border is highlighted while active)
- Do not pause when out of focus (safe for idle farming)
- Invincible plants
- Modify three types of currency (Silver coins, Gold coins, Diamonds)
- One-click level clear (triggers the current level's normal completion flow; no popup on success)
- Column planting (the "排山倒海" checkbox lets you plant a whole column at once)
- Zen Garden one-click watering, fertilizing, and fulfilling all plant needs (use after entering the Zen Garden)

## Notes
- Click the GitHub icon and repository URL `https://github.com/superjunjie/PVZ_Cheating` in the menu bar to open this project's GitHub page.
- The window name must exactly match the game's window title (including spaces, case, and version). Leading/trailing spaces are trimmed automatically. The default is `植物大战僵尸杂交版v3.19`.
- One-click level clear works with Hybrid v2.1 / v3.19 while in an active level. It triggers the normal clear sequence without a popup on success.
- "一键浇水" (Water All), "一键施肥" (Fertilize All), and "一键满足需求" (Fulfill All Needs) are below the level-clear button and work in the Zen Garden in Hybrid v2.1 / v3.19. Connect to the game, enter the Zen Garden, then click the corresponding button; the trainer finds matching plants and runs the game's own care logic ("一键满足需求" handles watering, fertilizing, bug spray, and music automatically). They do nothing in normal levels, and a message is shown when no plant matches.
- The "排山倒海" (column planting) checkbox is on the same row as the other switches. Connect to the game first, then tick the checkbox. Untick it to restore the original behavior; re-enable it after restarting the game.
- The "无冷却" (No cooldown) button shows "无冷却（已开启）" and highlights its border while active. Click "关闭无冷却" to turn it off.
- If the tool reports that it cannot access the game process, run it as administrator or reset the executable's integrity level: `icacls pvz_cheating.exe /setintegritylevel Medium`.

Updates are driven by personal usage satisfaction. If you have any questions, feel free to open an issue for discussion. New feature PRs are welcome.

![PVZ Trainer UI](docs/ui.png)
