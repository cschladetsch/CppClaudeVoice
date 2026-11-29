# Connecting accounts

Most skills need nothing set up. News, stocks, weather, translation, focus,
display, network and read-aloud work out of the box, with no keys. Five
skills need an account, and each keeps its keys under its own object in
`hey-computer.json`. That file is gitignored: keep it that way, because
these keys are as good as a password.

| Skill | What to add to `hey-computer.json` | How long it takes |
|---|---|---|
| Home Assistant | `"home-assistant": {"url": "...", "token": "..."}` | 2 minutes |
| Calendar (simple, read-only) | `"calendar": {"ics-url": ["https://..."]}` | 2 minutes |
| Calendar and Gmail (Google) | `"google": {"client-id", "client-secret", "refresh-token"}` | 15 minutes, once |
| Spotify | `"spotify": {"client-id", "client-secret", "refresh-token"}` | 5 minutes, once |
| Dev: CI status | nothing; sign in the GitHub CLI with `gh auth login` | 1 minute |

Until a skill is set up it still answers, and says what's missing.

- [Home Assistant](#home-assistant)
- [Calendar links (iCal)](#calendar-links-ical)
- [Google: Calendar and Gmail](#google-calendar-and-gmail)
- [Spotify](#spotify)
- [How `--login` works](#how---login-works)
- [Dev and CI](#dev-and-ci)

## Home Assistant

1. In Home Assistant, open your profile (bottom left), then **Security**.
2. Under **Long-lived access tokens**, choose **Create token**, name it
   "Hey Computer", and copy it. It's shown once.
3. Add it:

```json
"home-assistant": {
  "url": "http://homeassistant.local:8123",
  "token": "eyJhbGciOi..."
}
```

Then: "turn on the kitchen lights", "turn the lounge lamp off", "dim the
lamp to 30 percent", "activate movie night" (a scene or script), "is the
porch light on", "what's the bedroom temperature". Entities are matched by
their friendly names, so name them the way you'd say them. "All the lights"
means every `light.*` entity.

```mermaid
sequenceDiagram
    participant S as HomeAssistantSkill
    participant H as Home Assistant
    S->>H: GET /api/states (Bearer token), cached 10 s
    H-->>S: every entity with its friendly name
    S->>S: match "kitchen lights" against friendly names
    S->>H: POST /api/services/light/turn_on {"entity_id": [...]}
    H-->>S: 200
```

## Calendar links (iCal)

The quickest way to get "what's on today": a private link to your
calendar in iCal format. It's read-only and needs no app.

- **Google Calendar:** Settings, then your calendar under "Settings for my
  calendars", then **Integrate calendar**, then copy **Secret address in
  iCal format**.
- **Outlook.com:** Settings, Calendar, **Shared calendars**, **Publish a
  calendar**: choose the calendar and "Can view all details", then copy the
  ICS link.
- **iCloud:** in Calendar, share the calendar as a **Public Calendar** and
  copy the link (change `webcal://` to `https://`).

```json
"calendar": {"ics-url": ["https://calendar.google.com/calendar/ical/.../basic.ics",
                         "https://outlook.live.com/owa/calendar/.../calendar.ics"]}
```

Several links are fine; events from all of them are merged. Repeating
events (RRULE) are expanded.

## Google: Calendar and Gmail

Gmail has no simple link, so it needs a small Google Cloud app of your own.
It's free, and only you use it.

1. In the [Google Cloud console](https://console.cloud.google.com), create a
   project (any name).
2. **APIs and services**, then **Library**: enable the **Google Calendar
   API** and the **Gmail API**.
3. **OAuth consent screen**: choose External, fill in the app name and your
   email, and add yourself as a test user. Then **Publish app**. Without
   publishing, Google expires the sign-in after 7 days.
4. **Credentials**, then **Create credentials**, then **OAuth client ID**,
   type **Desktop app**. Copy its client id and secret into
   `hey-computer.json`:

   ```json
   "google": {"client-id": "1234-abc.apps.googleusercontent.com", "client-secret": "GOCSPX-..."}
   ```

5. Run `bin\hey-computer --login google`. Your browser opens; sign in and
   allow read-only access to your calendar and mail. Google will warn that
   the app isn't verified, which is expected for an app only you use
   (choose Advanced, then continue).
6. Paste the `"refresh-token": "..."` line it prints into the `google`
   object.

Then: "what's on my calendar tomorrow", "what's my next meeting", "do I have
any new email", "read my latest email", "any emails from GitHub". If you set
both calendar links and Google, their events are merged. Access is
read-only: it can't send, delete or change anything.

## Spotify

Starting music needs **Spotify Premium**; that's Spotify's rule for its API.
Without keys, "play ..." opens a Spotify search instead.

1. At [developer.spotify.com/dashboard](https://developer.spotify.com/dashboard),
   **Create app**. Any name and description; tick **Web API**.
2. Add the redirect URI exactly: `http://127.0.0.1:8888/callback`.
3. Copy the client id and secret into `hey-computer.json`:

   ```json
   "spotify": {"client-id": "...", "client-secret": "..."}
   ```

4. Run `bin\hey-computer --login spotify`, agree in the browser, and paste the
   `"refresh-token"` line it prints into the `spotify` object.

Then: "play some jazz", "play my Discover Weekly", "play So What by Miles
Davis", "play songs by Taylor Swift", "play the album Kind of Blue". Bare
"play", "pause" and "next" stay with the media keys, so they work with any
player. If nothing is playing anywhere, it starts on the first Spotify device
it finds (the desktop app on this PC, your phone), so one has to be open.

## How `--login` works

`--login` is a one-time sign-in using OAuth's authorisation-code flow. The
app listens on `127.0.0.1:8888` for up to five minutes, just long enough for
the browser to come back with a code. Nothing listens after that.

```mermaid
sequenceDiagram
    actor U as You
    participant A as hey-computer --login
    participant B as Browser
    participant P as accounts.google.com / accounts.spotify.com
    A->>A: read client-id and client-secret, make a random state
    A->>A: listen on 127.0.0.1:8888 (5 min)
    A->>B: open authorize URL (scopes, redirect, state)
    B->>P: sign in
    U->>P: allow
    P-->>B: redirect to 127.0.0.1:8888/callback?code=...&state=...
    B->>A: GET /callback
    A->>A: state matches?
    A->>P: POST token URL: authorization_code + client secret
    P-->>A: access token + refresh token
    A-->>U: prints "refresh-token": "..." for hey-computer.json
```

After that, the skills only use the refresh token. They swap it for a
short-lived access token when they first need one, and again when it
expires:

```mermaid
sequenceDiagram
    participant S as SpotifySkill / CalendarSkill / EmailSkill
    participant T as OAuthToken
    participant P as token URL
    participant API as Spotify / Google API
    S->>T: Get()
    alt cached token still valid
        T-->>S: access token
    else none, or expiring
        T->>P: POST grant_type=refresh_token
        P-->>T: access_token, expires_in
        T-->>S: access token (cached)
    end
    S->>API: request with "Authorization: Bearer ..."
    opt Spotify answers 401
        S->>T: Invalidate(), then refresh once and retry
    end
```

If you revoke the app's access (in your Google or Spotify account
settings), run `--login` again for a new refresh token.

## Dev and CI

The dev skill works on this repository by default. Point it elsewhere, and
name other repositories you want to ask about:

```json
"dev": {
  "repo": "C:\\code\\app",
  "build": ".\\bt.ps1",
  "test": "ctest --test-dir build",
  "github-repo": "me/app",
  "repos": {"voice": "C:\\Users\\me\\repos\\CppComputerVoice"}
}
```

"What's failing in CI" uses the [GitHub CLI](https://cli.github.com): run
`gh auth login` once. The GitHub repository comes from `github-repo`, or the
`origin` remote if that's unset.
