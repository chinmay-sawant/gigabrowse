# Pairing two of our own browsers

"Connect a Phone" speaks the protocol of KDE Connect, version 8. Its pairing shows eight characters, 32 bits of a hash of both public keys and a time. Somebody
between the two devices can try out keys until both screens show the same: about 4 billion hashes, a second or so on a graphics card. With the KDE Connect app this
stays as it is, with a warning, and only a pairing that the user begins here is taken. When both devices are GigaBrowse they use the exchange below.
Code: `src/net/phone_pair.c` (the exchange), `src/shell/phones.c` (who may ask, and when). No cryptographer has reviewed it.

## The exchange

Each browser says `"gigabrowsePairing":1` in its identity inside TLS, never in a datagram or before TLS. Steps are packets of the type `gigabrowse.pair`,
with `step` and 32 bytes in hexadecimal as `proof`. A is the side where the user chose Connect. `cert` is the SHA-256 of a whole certificate, as TLS has shown it.

| Step | From | Bytes |
|---|---|---|
| 1 commit | A | SHA-256("GigaBrowse pairing 1, commitment\0", certA, certB, nonceA) |
| 2 answer | B | nonceB |
| 3 reveal | A | nonceA. B computes step 1 again and compares in constant time |
| 4 yes | both | nothing: the user says that the characters are the same |

Both show the first 30 bits of SHA-256("GigaBrowse pairing 1, characters\0", certA, nonceA, certB, nonceB) as six characters of 32, in two groups of three, without I, L, O and U.
A device is kept when its yes and the yes of the user here are both there. From then on the whole certificate counts, as with any phone.

## When a question of another device is shown

Only when it says to be GigaBrowse, the user is looking for devices (three minutes), `about:phone` is the tab in front of a window, and no other question is open. Three such
questions are taken in one search, whether they came to an end or not. Nothing is shown before step 3 was right; for that there are five seconds. Then the user has a minute.
After a no, or a wrong step, no device with that address gets another try in this search.

## What it holds against

| Attempt | What happens |
|---|---|
| A device in the middle with a certificate of its own on each side | Both sides hash the certificate they see. It has to choose its nonces before it learns the last nonce of either side, so nothing can be searched for: one guess in 2^30 (about a billion) for each try |
| It relays the steps unchanged | The certificates differ, so the commitment is wrong at step 3 |
| It relays the bytes of TLS unchanged | Then it is a cable: the two pair with each other, and it reads nothing |
| It gives up quietly when the characters would not match | That counts as one of the three tries of a search. When we began, we have already shown the characters, and the user has to begin again |
| It takes our extension out, so that both fall back to KDE Connect | Both pages say that the device does not say it is GigaBrowse, that this is the weaker way, and not to connect if GigaBrowse runs on it. Neither side takes a question in the old way, so the user would have to press Connect on both |
| It takes it out on one side only | One screen shows six characters in two groups, the other eight in one |
| It says to be GigaBrowse and then pairs in the old way | Refused: from such a device the old way is not taken |
| Replay of an earlier exchange | Both nonces are new for each try, and each is in the hash. An old commitment gets another answer |
| Our own messages sent back to us | The order of the certificates differs in the commitment. The same certificate on both sides is refused |
| Both begin at once | The side whose certificate has the smaller hash goes on. The other drops its nonce, which nobody has seen, takes a new one and answers |
| A wrong reveal, a step that is not due, a second commitment in one try | The try ends, what belonged to it is overwritten, the user is told |
| A late reveal | The try is over by then, and nothing happens |
| A nonce used twice | Ours come from the system for each try, and a try cannot begin twice. If the other side repeats its own, ours still make the characters new |

## What it does not hold against

- A guess: one in 2^30 for each try.
- A user who says yes without comparing, or in spite of the warning about the weaker way. In that way the characters can be forged, as before.
- Somebody who can choose the names: a stranger may call itself as your phone does. The characters tell them apart, the name does not.
- Somebody in the network who keeps you from pairing, by using up the three questions, or by cutting connections.
- A device that is itself taken over, before or after. The process for phones (`docs/SANDBOX.md`) says which certificate the other side has proven: whoever takes that process over can lie about it.

Somebody who connects while you look for devices, and a device that is paired, learn from the identity that this is GigaBrowse.

When two browsers call each other at the same moment there are two connections. Both keep the one that the side with the smaller id has made.

## Tests

`tests/net/phone_test.c` has the exchange and each attempt of the table on it, `tests/sandbox/test_phones.c` two browsers with a confined process each and a third between them,
`tests/shell/test_phones.c` the page in both roles against a stand-in that shares no code with ours. It has not been tried between a real Android phone and a computer.
