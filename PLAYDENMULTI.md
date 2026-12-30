# PlaydenMulti

Fork of [Playden](https://github.com/leolobato/playden-ps5) (GPL-3.0) adding saved
multi-account switching for Steam, Epic and GOG. Same app title `FAKE77031`, same
`/data/playden` data — installing over stock Playden keeps your existing login.

## How it works

- Settings › Accounts › Steam / Epic / GOG › **Steam accounts…** (etc.) lists saved
  accounts, **Add account…**, and **Remove** for non-active accounts.
- Your current sign-in is copied (never moved) to Profile 1 on first run. No relogin.
- Switching saves the current account first (captures rotated tokens), swaps the
  session file atomically (0600), and signs in immediately in the same session (Add opens the sign-in prompt;
  switching a saved account restores it now). No restart, no dead empty slot.
- Switching is blocked while a game is running or a download is active.
- Downloads don't need switching: installing or updating a game owned by another
  saved account runs with that account's saved sign-in, in the same queue as
  active-account downloads, so games from every account can be queued at once.
  The active account stays signed in (Steam owner downloads use a separate
  connection); rotated Epic/GOG tokens save back to the owning slot only. If the
  owning sign-in is missing, the job waits instead of downloading as the active
  account. Playing an installed game still uses the active account.
- Unlimited slots (3+ Steam accounts verified in the profile-store fixture).
- Library: **All** is the merged library of every saved account (the default). With two or
  more saved accounts the Library rail also lists each account (Steam/Epic/GOG) with its game
  count; choosing one browses only that account's games (a game two accounts own shows under
  both). Search always covers every account, whatever account is being browsed.
- Friends merge across saved Steam accounts: the active account is live,
  other accounts contribute cached friends with an owner badge (status is
  never shown live for a cached account; duplicates dedupe).
- Mods folder / Storage & saves rows show the real game folder path and
  installed size/cloud state in their sheets. Only sign in with accounts you own. There is no token
  export/share feature; saved sign-ins stay on this PS5, unencrypted like upstream,
  so more accounts means more to protect — remove slots you don't use.
- Stock self-update is disabled in this fork so an upstream update can't overwrite
  it. Runtime kit and publisher pack checks still run.

## Install

Back up `/data/playden/user` first. Copy the built `FAKE77031` folder over
`/data/homebrew/FAKE77031`, let ShadowMount rescan, launch. Rollback: reinstall
the stock app folder; your data and logins are untouched.
