# Sync

How data moves between your own devices.

Bookmarks, spaces with their pinned tabs and folders, favorites, settings and, if chosen, history and passwords go
between a user's own devices through a folder that something else carries around: iCloud Drive, a network, a USB stick.
There is no account and no server of ours, and nothing is written before the user begins on `about:sync`.

## Files of the folder

Every device writes its own files only, so whatever carries the folder never has two versions of one to settle. There are
up to three for each device, one for each part (`m` bookmarks with their notes and highlights, spaces, favorites, settings; `h` history; `p` passwords), and a letter
(`l`) once it has removed another device. In each is all that the device knows of that part.

- Root key: 128 random bits, shown as twelve words (BIP 39) or as a picture code of the same words.
- Keys made of it by HKDF-SHA-256: one for names, one for contents.
- Name: 16 bytes of HMAC-SHA-256 over the part and the signing key of the device, so it does not tell what is in the file
  or which files are of one device.
- Contents: AES-256-GCM with a random nonce, the name bound to it. Inside: version, part, the open keys of the device, time,
  a counter, its name, the records, an Ed25519 signature over all of that, and zeros up to a size in steps of at most an eighth.

Whoever has the folder without the words sees how many files there are, their rough sizes and when they change. Files that do
not open, or are signed by somebody else than their name says, are passed over.

The secrets of a device (root, Ed25519, X25519 and a key for its own copy) are in the store of the system. Its copy of the
records is in the profile as `sync`, `sync-m`, `sync-h` and `sync-p`, sealed under the last of these.

## Records and merging (`sync_log.c`)

A record has a key, a value, and a count of changes by each device. A version whose counts cover those of another is the later
one. Versions made apart are settled alike everywhere, in whatever order they meet:

- changed here and deleted there: it stays (but a deleted page of the history goes, unless it was visited later);
- two addresses for one bookmark or pinned tab: both stay, one as an entry of its own;
- two passwords for one account: the one changed last, the other as its previous one or in its note;
- two versions of what is known about a kept page: the highlights of both, and both notes, one below the other;
- anything else, such as a setting: the change made last.

Only what the profile has had can be deleted by it, and what is missing at the first look after a start was lost with a file, not
deleted: it comes back. When a device joins, what it has is added, and its settings give way.

## Removing a device

The remover makes a new root and writes a letter under the old one: the new root sealed for each device that stays (X25519, a key
pair for each box), and the signing keys of those that go. The others read it and go on under the new root by
themselves. The removed device keeps what it has read. If two devices remove others at the same time, the words are asked for.

## Limits

- Copies of kept pages stay on each device, and so does all that was kept in a space with a lock but its address. A highlight or
  a note that one device deletes while another changes something about the same page comes back. A note has room for 4000 bytes.
- Cards, passkeys, extensions, site searches of your own, live folders, cookies, and open tabs stay on each device.
- A device that was removed and has kept the old root can still write a letter under it. Those who have gone on do not
  look for files under the old root any more, but one that was off in the meantime might follow the wrong letter; it
  then says that there are new words, or that it was removed.
- Someone who can write to the folder can put an older copy of a file back. That brings back nothing, since the records count
  their changes, but it can hold back what is new.
- That a page was deleted from the history is told for half a year. A device that was off for longer brings the page back.
- The folder is looked at every minute while the browser is open.
- A device that is off when the key changes stays in the list and gets the new key from the letter when it is on again.
- When windows show the same tabs, those of the first count for all.
- What was deleted in the last seconds before the browser crashed can come back.
- The picture code is only shown: the browser itself does not read one with the camera.
