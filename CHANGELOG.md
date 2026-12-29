# Changelog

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
