# Changelog

## 0.1.7

- Uses SPR Recomp 0.5.1.4. While the game is built, the launcher's bar moves through every step: it counts the files
  compiled and the shaders prepared. Before this it stayed still for the whole build of about 25 minutes. This works
  in current launchers too.
- If the build fails, the launcher can show what went wrong in words, not only a code.

## 0.1.6

- Uses SPR Recomp 0.5.1.3. The launcher puts the mod in place before it builds the game, and SPR Recomp 0.5.1.2's
  setup took the mod's folder for somebody else's files. It stopped at once with "the setup ended with code 1". If
  your setup stopped like that, choose Set up again: nothing needs deleting.

## 0.1.5

- If your Splatoon Raiders base game and update 65536 are two separate .nup files, the launcher (0.4.4 or later) joins
  them into the single .nup the setup needs. It deletes the separate files only once the joined one checks out byte
  for byte. With older launchers, give the joined .nup yourself, as before.
- Only update 65536 is verified. Given another update, the launcher uses the newest one you have: it builds, but it's
  experimental.

## 0.1.4

- Your friends can see what you're doing: "In a crew room (2/4)" while you wait in one, "In a raid" while a raid is
  on, and nothing outside a room.
- When you call for help in a raid, your friends get an invitation saying so, once. They get one when you open a
  crew room too, while you're still alone in it. Joining somebody else's room or answering a call doesn't notify
  anyone.
- This needs an Infinity sign-in and a server that takes Infinity accounts, such as the official one. Friends see it
  once their launcher can show it; until then they only see that you're playing.
- Uses the newest Infinity SDK.

## 0.1.3

- The server's public status counts rooms by whether anybody can join them: `crew` for a crew room taking recruits,
  `crew-closed` for one that isn't, and `rescue` for a call for help. The Infinity site can then tell players when a
  room they can join opens. Before this, the status counted none.
- Each player's own room tells their mod what kind of room it is, whether a raid is on, how many are in it, and
  whether they are the one who called for help. It's the groundwork for showing friends what you're doing.
- The texts for that, in every language, plus English. Nothing shows them yet.

## 0.1.2

- Uses SPR Recomp 0.5.1.2. 0.1.1 still asked for a folder: once the recomp was unpacked, the launcher followed the
  recomp's own recomplauncher.json, which kept the old form. 0.5.1.2's asks for the .nup file too.

## 0.1.1

- The launcher asks for your .nup file when it sets the game up, and hands it to the setup. In 0.1.0 it offered a folder
  and the setup stopped at once.

## 0.1.0

- First version: Splatoon Raiders online with friends on community servers, with an Infinity account or an account of
  the server (gamertag and PIN).
- Crew rooms: create one, join a friend's, or find one by keyword. A room goes on under the member who stays when its
  host leaves, and takes recruits again once reopened.
- A call for help is matched only with players who answer it. Answering ("Go Help") is not tested yet: the game offers
  it later in its story than our test saves reached.
- The server comes with the release: `raidersmp-server-0.1.0.zip` holds `server` for Linux (static, any distribution) and
  `server.exe` for Windows.
