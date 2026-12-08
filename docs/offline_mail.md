# Design note: in-game mail for season-end item transfers (GitHub #90)

Status: investigated, not implemented.

## What the game has
- The console build has a full mail UI (`ConsoleMail` screens, mailbox notifications) and the
  protobuf messages behind it. A mail (`D3.Items.Mail`) has sender and recipient account ids, a
  title and body, a status, times, an **item list as its attachment**, a **partition id** and the
  **season it was created in**. That is exactly what Blizzard used to send the season stash to the
  non-season stash.
- Mail is **server data**. It lives in the online account snapshot (next to the account and hero
  definitions), not in the console save. The client asks for it with fetch/poll messages
  (`CMSG_FETCH_MAIL`, `CMSG_POLL_MAIL`) and acts on it with `MailOperation` (retrieve, delete, read),
  which the server answers with `MailContents` and `MailOperationResponse`.
- The offline save (`account.dat`, `D3.Account.SavedDefinition`) has no mailbox field. Offline,
  the requests are never answered, so the mailbox stays empty.

## Options
1. **Emulate the mail service** (true in-game mail): hook the client's fetch/poll the way the
   "Offline Seasons" patch answers the Seasons.txt/Config.txt requests, answer with a
   `MailContents` built from a local mailbox file, then handle "retrieve" by putting the item into
   the bag and confirming. This needs reverse engineering of the client-side request and response
   paths in `eboot.bin`, the partition rules, and how a retrieved item enters the inventory. It is
   weeks of work, and a mistake can lose items.
2. **Season-end conversion in the launcher** (same result, no mail UI): when the offline season
   rotates, or when the player asks, back up the saves, then with the same tooling as
   `scripts/cosmetics.py`:
   - convert the seasonal heroes to non-season heroes (as the real season end does);
   - move the seasonal stash's items into free space in the non-season stash. Items that don't fit
     stay in a "season leftovers" list that can be moved later, so nothing is deleted.
   This needs the stash and partition layout of the save (partitions are already understood:
   `SavedDefinition.partitions`) and the hero's season fields. Rough effort: 3–5 days with tests,
   and every change keeps a backup.
3. Show the items in a launcher page and let the player pick what to move. This builds on 2.

## Before any of that
Check what the game does today with a seasonal hero whose season is no longer the active one
(after "Rotate seasons" in the launcher): whether the hero stays playable as seasonal or is
refused. That decides whether option 2 is needed or only nice to have.

## Recommendation
Option 2 for a later version: it gives players the outcome they want (season loot kept in
non-season) with a backup and no risky client patching. Option 1 only if someone wants the real
mailbox UI.
