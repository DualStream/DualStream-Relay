# Changelog

## 0.3.12

### Whatnot

- Whatnot Show Tools: stream a Whatnot show from your Mobile canvas while
  your main canvas and the relay carry on as they are. Turn the connection
  on in the DualStream settings and save a password, then connect Show
  Tools to it the way it connects to OBS. The show goes straight to
  Whatnot, not through the relay.
- Show Tools always uses the port OBS's own WebSocket server uses by
  default, so only one of the two can be on. The settings card says so
  when the port is taken.

### Aitum Stream Suite

- Inside Stream Suite the relay is Aitum Relay, powered by DualStream, in
  every window that names it.
- Sign in, or create an account, in a window inside OBS. Your browser is
  still there if you would rather use it.
- An account window shows your plan and when it renews, opens billing, and
  signs you out.
- Add, edit and remove destinations, and open the DualStream settings, from
  Stream Suite's Outputs dock.
- Test your upload from the Outputs dock, with no sign-in. A test takes
  about seven seconds and sends under 8 MB. It never runs beside a stream
  or a recording, and stops if you start one. A stream through the relay
  takes a fresh reading each time it starts.
- Signed in with destinations set up, OBS's stream goes to the relay on its
  own when it was going nowhere yet or to a platform the relay already
  carries, unless you chose to stream direct. Signing out sends it back to
  where it went before.
- A Twitch output with a stream key is hidden while the relay carries your
  connected Twitch account, so Twitch is not shown twice.
- DualStream's windows and controls take Stream Suite's look.

### Changed

- Adding a destination now has two tabs, one for your connected accounts
  and one for a stream key. Connect another platform opens your account
  page already signed in.
- Before routing to the relay, the encoder question lists each setting it
  would change, from what you have to what it would be.

### Fixed

- Platform icons in DualStream's windows are no longer cropped under some
  themes.

## 0.3.11

### Twitch

- Twitch Test Mode: a switch in the DualStream settings sends your Twitch
  stream to Twitch Inspector instead of going live, so you can try a setup
  out first. It covers every Twitch channel you have connected when the
  stream starts, and each one it covers says so on its row in the dock. It
  turns itself off when OBS closes. If Test Mode cannot be turned on for
  your channels, the stream does not start rather than go out live.
- When Twitch asks for a vertical quality in its ladder, it is now made from
  your Mobile canvas instead of squeezed out of your desktop picture. With
  no Mobile canvas open, the dock says so and Twitch gets your stream as one
  picture.

### Aitum Stream Suite

- Sign in to DualStream from Stream Suite. While you are signed out, Stream
  Suite can open the same sign-in the DualStream dock uses.
- Route OBS to the relay from Stream Suite, with the same encoder questions
  the dock asks. It is offered while OBS is not streaming.
- An output sent through the relay now says OBS is not streaming to the
  relay when that is why it cannot go live, instead of saying it goes live
  when OBS starts streaming.

### Fixed

- A Twitch destination could show as rejected, saying nothing being sent
  fits it, when Twitch asked for a single quality. That quality is now sent.
- A stream that goes out as one picture no longer leaves a layout behind
  from an earlier start, which could make the relay wait for qualities that
  never arrived and turn destinations away.

## 0.3.10

### Premium

- Get Premium now opens a window in OBS with the plans and prices. Pick one
  and Stripe's payment page opens right there, so you never leave OBS to
  pay. Once the payment goes through, the dock switches to the relay with no
  restart. If OBS has no built-in browser, the page opens in your web
  browser and the window checks the payment when you come back to OBS.
- Aitum Stream Suite's Get Premium button opens the same window.

## 0.3.9

### Encoders

- If your stream encoder in OBS is set to HEVC or AV1, your stream now goes
  out in H.264, on the same kind of hardware: NVIDIA for NVIDIA, AMD for
  AMD, Intel for Intel. Twitch and some other platforms take H.264 only.
  Your OBS settings are not changed, and the dock says which encoder the
  stream went out on. A canvas set to a 10-bit or HDR color format is
  converted to 8-bit SDR for it.
- If no H.264 encoder will start on your computer, the stream goes out on
  your own encoder instead of not at all, and the dock says which platforms
  miss out.
- When Twitch turns a stream away because it is not H.264, the destination
  now says so in plain words, with what to change.

### Facebook

- Facebook ends every live video after 8 hours. When it does, the dock now
  says so, with a button that opens Facebook Live Producer. Start a new live
  there and the relay reconnects by itself. The destination's row says the
  same, and so does its row in Aitum Stream Suite.

### Upload

- A busy connection at a high bitrate no longer drops your stream into a
  reconnect. The plugin's connection now has room for everything the relay
  can still use while the line catches up.
- The upload measurement no longer overcounts lost packets on a connection
  with a long round trip to the relay, which could start your stream lower
  than the line can carry.
- Resends now get as much of your upload as the stream itself, so a burst
  of lost packets, a lost keyframe for one, clears before the relay gives up
  on it.
- The upload budget now weighs resends over whole keyframe intervals. A
  burst the connection recovered no longer lowers your bitrate; loss that
  holds still does, to what the connection actually delivered.
- After lowering your bitrate, the budget climbs back to the rate that
  failed in small steps and holds there before going past it. Cable
  connections that allow short bursts above their real speed no longer get
  pushed back over it.
- A full connection is no longer mistaken for other traffic on your
  network, which used to put back a bitrate the line had just shown it
  could not carry.

### Fixed

- The warning that your encoder is not sending the headers the relay needs
  is now shown in red ahead of every other note, and no longer replaces
  what the dock had to say about a Twitch ladder.
- A YouTube destination that needs YouTube connected again now says so,
  instead of reporting a network problem.
- Choosing One stream or Two streams for a YouTube destination is now kept
  only once the destination saves, so a save that fails or is cancelled no
  longer changes what the dock tells you before you go live.
- Starting a stream no longer stops with a warning that the stream key is
  not this account's when only the relay's latency figures in the server
  address had changed.
- When the relay can't send to a destination, the dock and Aitum Stream
  Suite now say why in plain words, instead of showing a code such as
  MISSING_CUSTOM_RTMP. That one now tells you to paste the new server URL
  and stream key TikTok gives you each time you go live.

## 0.3.8

### YouTube

- A YouTube destination can now send Desktop and Mobile as one YouTube
  stream, with Mobile as its vertical stream for viewers on phones. In the
  destination's Edit window, set Mobile on YouTube to One stream and follow
  the three steps: create the stream on YouTube, turn on its vertical stream
  in YouTube Studio with the stream key "DualStream Mobile", then confirm it
  here. Each step is marked Done as you finish it, and the key has a Copy
  button. Choosing One stream sets Sends to Desktop and mobile for you.
  YouTube needs the YouTube Studio step for each stream.
- Two streams sends Desktop and Mobile as separate YouTube streams, as
  before. Switching back to it turns the one-stream setup off.
- If YouTube holds your stream because it isn't getting the vertical
  stream, the dock shows it in red with the key to pick and a button to
  open YouTube Studio. The stream starts as soon as YouTube gets it.
- Before you go live, the dock says when a destination set to one stream
  isn't set up for the next stream, or its YouTube Studio step isn't
  confirmed, because starting then sends Mobile as its own YouTube stream.
  Its button opens the steps. If the one stream cannot be used, the
  destination's row says Mobile went out on its own.
- Taking Mobile off a live destination that uses one broadcast now says
  what really happens: the vertical feed stops and the broadcast keeps
  going.

## 0.3.7

### Upload

- The plugin now fits your stream to your upload. Pressing Start Streaming
  spends about seven seconds measuring what your connection can carry, and
  the stream starts a little under that. While you are live it turns the
  bitrate down as soon as your router starts to back up and climbs back once
  the line is clear, so a slow connection gets a stream that holds instead
  of one that breaks up, and everyone else on it keeps their internet. The
  bitrate set in OBS is the most it will ever send.
- Streams through DualStream now always use constant bitrate (CBR), which is
  what lets the rate move while you are live. A Target Quality setting keeps
  its maximum bitrate as the rate.
- Your desktop and mobile streams now go out on this plugin's own connection
  and share one budget for your upload. Before, OBS sent them, and over SRT
  it resent anything lost at full speed, so on a thin upload the stream
  could swamp the line, cut out on your platforms, and stall every other
  connection in the house.
- A Twitch ladder is now sized to what your connection carries rather than
  to the bitrate set in OBS.

### Twitch

- A Twitch destination on your Desktop canvas alone now gets a ladder of
  qualities, so viewers can pick a lower one instead of seeing only Source.
  The ladder is held to the bitrate set in OBS, or to what your connection
  carries if that is less, and the dock says how many qualities Twitch is
  getting.
- When every quality Twitch asks for would come out smaller than your
  canvas, Twitch now gets your stream as one picture at full size instead,
  and the dock says why.
- Settings has a Twitch accounts card: it shows which Twitch account you are
  streaming to and switches to another saved one in a click. Your relay
  destinations follow the switch.
- Twitch added with a stream key is turned away, because Twitch streams go
  through your connected Twitch account. The plugin now says so in plain
  words and tells you where to add it instead.

### Destinations

- X is supported as a destination, with its own logo, and its errors are
  explained in plain words. X takes the desktop picture only.
- More of the reasons a platform can turn a stream away are now explained in
  plain words.
- Adding TikTok now tells you where its server and stream key live, and that
  TikTok gives you new ones every time you go live.

### Aitum

- Works with Aitum Vertical and Aitum Stream Suite. When either one is
  installed, your mobile stream is the vertical canvas you already lay out
  there, and the Mobile panel says so.

### Fixed

- Signing in to a different DualStream account could keep sending your
  stream to the previous account for up to half an hour, while OBS showed a
  healthy stream. The stream is now refused until the right stream key is in
  place, and if OBS is ever streaming without anything arriving on your
  account, the dock says so.
- When a Twitch ladder could not be had and the stream went out as one
  picture, an NVIDIA, AMD or Intel encoder could send it without the headers
  the relay needs, so your platforms showed the standby screen for the whole
  stream. The headers are now read from the encoder as soon as it has them.
- If the same account goes live from another device, OBS now stops
  streaming here and tells you which device took the show over.

## 0.3.6

### Audio

- Each destination can now be served its own audio. OBS already sends every
  audio track you tick under Settings, Output, Streaming, and a destination
  now says which of those tracks it receives, so a soundboard left off
  track 2 can reach Twitch and not YouTube. Choose it when you add a
  destination with a stream key, or on any destination under Edit. A source
  is put on a track in the Audio Mixer, under Advanced Audio Properties.
- A Twitch dual format broadcast also archives a VOD track, and you can now
  say which of your tracks it keeps. Left on the same track as the stream,
  it archives what went out, which is what it always did.
- Your mobile stream keeps its own mix, the one the DualStream Mobile
  Sources dock switches sources out of, and it no longer takes a track your
  desktop stream is sending. Before, it only knew about the single track
  OBS uses for other servers, so it could land on one of yours.

### Fixed

- Going live without multi-size output no longer runs into the
  arrangement left over from a stream that had it. The relay keeps the
  last arrangement asked for, so a stream that was not sending those
  sizes still had every destination bound to one that never arrived, and
  the relay took the program down once the contribution proved it. Going
  live now clears that arrangement first, and only ever the one this
  plugin stored: a stream running from the DualStream desktop app is
  left alone.

## 0.3.5

### Destinations

- Facebook Live, Facebook Reels and TikTok are easier to find. They were
  always there, under a heading that read Custom RTMP, which is not what
  anyone goes looking for. That section is now called Add with a stream
  key and says which platforms it covers. Choosing Facebook also tells you
  where its stream key lives and which setting keeps it working next time.
- A destination added with a stream key now says what it accepts: 1080p,
  1440p or 2160p. Each destination is served the largest size it takes, so
  a server left at 1080p is never sent more than that.

### Picture

- A canvas above 1080p can now go out at more than one size, with each
  destination served the largest it accepts. A 4K canvas can reach YouTube
  at 4K while Twitch is served 1080p from the same stream, instead of every
  destination getting the same one. Your computer encodes each size, so
  both the upload and the encoding load grow with them. This needs a
  DualStream subscription and is arranged per account.
- The warning about a canvas above 1080p read as though DualStream capped
  you at 1080p, which it never did. It now says what actually happens, and
  where your canvas is going out at more than one size it says that
  instead of warning you about something that is working. While you are
  live it names the sizes going up.
- The dock now notices a change to your canvas or output resolution. Until
  now everything it said about the picture was worked out the last time
  something else changed, so switching to 4K left the old answer on screen.

## 0.3.4

### Standby screen

- Disconnect protection can now show something of your own in place of
  the DualStream standby screen. Settings has a Standby screen card:
  choose an image, a GIF or a video up to 50 MB (PNG, JPEG, GIF, MP4 or
  WebM), and that is what viewers see while the relay holds your stream
  up. One file covers both your desktop and mobile streams, fitted
  inside each frame. A GIF or a video loops, and a video plays its first
  60 seconds. Remove it at any time to go back to the DualStream screen.

### Relay

- The warning about a video bitrate the relay will not carry now appears
  above 7500 kbps, where it used to wait until 8100. 7500 is the figure
  every account clears, and above it the relay can re-encode your stream
  at lower quality for the rest of the session, so the warning now lands
  where that starts to happen.

## 0.3.3

### Mobile

- Flipping a source now mirrors it where it stands. It used to mirror
  around the item's position, which pushed the picture off the frame.
- Fit to screen and Stretch to screen now set a plain scale on the item,
  so its outline is its picture: it selects, drags and resizes as itself
  rather than as a box the size of the whole frame. Layouts saved by the
  first release are converted the same way, once per scene, and a
  transform you set afterwards in OBS's Edit Transform dialog is kept.
- A source added before it has a picture, such as a capture that has not
  started or a page still loading, is placed in the frame the moment it
  reports a size, and once more before its scene goes on air.
- A mobile scene made from a desktop scene that was still empty now lays
  out the sources added to it later the way a new scene is laid out: the
  largest visible source fills the frame and is shown, the rest arrive
  hidden. Before, everything added to such a scene arrived hidden and the
  mobile frame stayed black.
- The Mobile Sources panel says when a scene has sources but none of them
  is shown on mobile, and which control shows one.
- In studio mode the mobile panels show and edit the preview scene, the
  one you are preparing, and the mobile preview draws it. The mobile
  stream keeps the program scene until you transition, as your desktop
  stream does.
- Selecting an item in the mobile preview selects it in the scene itself,
  so OBS's Edit Transform dialog follows your selection there too.

### Destinations

- Changing which picture a live destination sends now asks first and says
  what happens. On Twitch the change waits for the next go-live. Elsewhere
  the picture taken away ends its broadcast for this stream, and changing
  it back starts that picture again as a new broadcast. Adding a picture
  asks nothing.
- Saving a YouTube destination sends only the fields you changed, and
  clears a field you emptied. Everything the desktop app stored on the
  destination stays as it was.
- The YouTube dialog now explains how a stream scheduled in YouTube Studio
  is used: desktop takes it as is when it starts within 12 hours of going
  live, and mobile is its own broadcast that takes the dialog's fields
  first and copies the Studio stream for anything left empty.

## 0.3.2

### Dual format

- Twitch can ask for the mobile picture in HEVC, and for some channels it
  does so at 60 fps whatever it is told. The plugin now offers HEVC when
  this computer has a hardware HEVC encoder, encodes every rung in the codec
  Twitch dictated, and carries HEVC in the contribution. A computer without
  an HEVC encoder is asked for the desktop ladder alone instead.
- Start Streaming no longer fails over the ladder. Whatever goes wrong in
  preparing dual format, the stream starts: with the desktop ladder only, or
  with OBS's own encoder alone, and the panel says what was left out and why
  while you are live. Twitch's own reason is shown when it declined.

### Mobile

- The mobile preview showed a black canvas, and the mobile stream never
  started, when OBS already had an output running as it loaded the scene
  collection: a virtual camera or NDI feed started at launch, a recording,
  anything. OBS will not give a loaded canvas its video mix while any output
  runs, so the mobile canvas is now rebuilt with its mix in place instead.
- The mobile preview went white after its dock was floated, docked or moved
  to another screen. The preview now follows its window through those moves.
- OBS could crash a moment after Start Streaming with a mobile destination
  on: a second start request arriving while the mobile output was still
  connecting tore the first one down mid-connect.
- The mobile stream now goes out at the bitrate your desktop stream is
  tuned to, capped by the relay's figure for it, instead of a fixed
  6000 kbps. With both canvases on, your upload carries twice the desktop
  rate; before, it carried the desktop rate plus 6000.
- The panel now states the total upload both canvases take while a mobile
  destination is on, and the standby banner says when the cause is an
  upload that cannot keep up rather than a dropped connection.

### YouTube

- A stream you scheduled in YouTube Studio is now the one that goes live,
  with its own title, description, privacy and ad settings, instead of a
  new broadcast called "DualStream Live" with ads off beside it. The mobile
  broadcast takes the same title and settings. The destination dialog says
  so, and its own fields are overrides.
- Saving a YouTube destination no longer drops the settings the desktop app
  stored on it, and privacy can be left as set on YouTube instead of being
  forced to Public on every save.

### Relay

- The bitrate and keyframe figures in the panel's notes and the tune dialog
  now come from the relay, resolved for your account: a Twitch partner's
  line sits higher than everyone else's and is no longer flagged.
- A destination that is live but not getting what you sent, because the
  relay had to re-encode it, dual format was dropped, or a YouTube latency
  setting caps it, now says so under its row in plain words.
- The panel showed a destination as rejected while it was live, for the
  whole stream. The relay keeps a status row per attempt to carry a
  destination and the panel took the first one; it now shows the attempt
  that is running. The live and issue counts in the summary follow.

## 0.3.1

### Mobile audio

- You can now choose what is heard on mobile. The DualStream Mobile Sources
  panel ends with a list headed "Heard on mobile": every source in the scene
  that has audio and every audio device from Settings, Audio, each with a
  check box. Everything is ticked until you untick it, and your desktop
  stream is never affected. Twitch dual format is one broadcast, so its
  mobile picture keeps the desktop stream's audio; the list says so whenever
  a dual format destination is on.

### Changed

- One name for each side of your stream everywhere in the plugin: Desktop
  and Mobile. The panels formerly called DualStream Vertical and DualStream
  Vertical Sources are now DualStream Mobile and DualStream Mobile Sources,
  a destination sends to Desktop, Mobile or Desktop and mobile, and no note
  speaks of vertical, portrait or landscape any more.

### Fixed

- When Twitch declines dual format, the panel and OBS's error dialog now
  show Twitch's own reason instead of a bare code. A fractional frame rate
  such as 29.97, which Twitch refuses, is called out before you go live.
- Any source shown on both desktop and mobile (a media source, a browser
  source, a game or window capture with audio) was heard twice, about 6 dB
  louder, on every stream and recording while Mobile was on. Mobile no longer
  mixes its own audio into your streams; an existing setup is rebuilt once,
  the next time nothing is streaming or recording.

## 0.3.0

### Twitch dual format

- A Twitch destination can now be set to dual format. Your landscape and
  vertical scenes go out to Twitch as one Enhanced Broadcasting session, with
  every rendition Twitch asks for encoded here and carried to the relay on
  one connection. Turn on the vertical canvas, set the Twitch destination to
  "dual format", and press Start Streaming as always.
- The relay is now a streaming service of its own in OBS rather than a custom
  server. OBS applies the relay's keyframe interval and bitrate cap at every
  stream start the way it does for any listed platform, refuses an encoder
  the relay cannot take before the stream begins, and a connected platform
  account can no longer overwrite the relay stream key. Profiles routed by
  an earlier release move over on their own.

### Fixed

- A profile that once had Enhanced Broadcasting turned on for Twitch could
  not start a relay stream at all: OBS refused every Start Streaming press
  with a missing configuration dialog. The switch is now turned off for a
  relay profile, and the panel says when a restart is needed for it to take.
- The panel no longer says the relay tops out at 1080p and re-encodes what
  it receives. It carries what you send; the notes now give the relay's real
  figures, and a keyframe interval or bitrate the relay would refuse is
  called out before the stream starts rather than discovered as a quality
  drop mid-stream.
- The relay panel now says when the mobile side of your stream is off, or on
  with nothing taking it, and can turn the vertical canvas on from there.
- Vertical layouts remember the canvas size they were made for and are
  scaled to a new one, when the relay's portrait size changes, the next
  time no output is running.

## 0.2.1

### Fixed

- Streams no longer fail with an endless reconnect loop when OBS has a
  connected platform account. OBS quietly swaps in that account's own stream
  key at every stream start; the relay key is now put back before the
  connection opens, every time. The panel still recommends disconnecting the
  account, but it no longer breaks streaming.
- Your relay ingest details are re-checked at every stream start and
  refreshed when they have been sitting unused, so a key rotated from the
  website no longer strands OBS on the old one.
- Going live over SRT starts a few seconds sooner. The plugin was asking for
  a larger network recovery window than the relay uses, which delayed every
  stream start by that difference; it now follows the relay's window.
- While you are live, a brief hiccup reaching DualStream no longer flips the
  whole panel to Offline. Your stream was never affected; now the panel says
  so too, in a note, while staying on Live.
- If a stream ends on an error, the panel now says what happened, in plain
  words, with the exact error underneath, instead of returning to Ready as
  if nothing happened. The same detail lands in Copy diagnostics.
- The panel now warns before you go live when your encoder is set to a video
  or audio format the relay cannot take, in simple output mode as well as
  advanced. Previously the stream connected fine and reached no one.
- If your sign-in expires, the panel asks you to sign in again instead of
  silently signing you out and forgetting the stream keys you had typed in.
  Those now survive until you sign out yourself.
- The settings saved by "Restore previous settings" are now encrypted on
  disk, the same way as everything else the plugin stores, and are no longer
  overwritten once taken.

## 0.2.0

### Try it without a subscription

- You can now set up one streaming destination without an active
  subscription. Enter a server address and a stream key from any platform,
  and choose whether it carries your normal scenes or your vertical ones.
- Vertical streams start from a **Go live** button in the DualStream Vertical
  panel. OBS's own Start Streaming button always sends your normal scenes, so
  it cannot carry a vertical one. The panel tells you which button to press.
- That button now says what is happening while it works: starting, live, and
  ending each look different, and it cannot be pressed twice by mistake.
- Once saved, the destination tidies itself into a single line showing where
  it sends and which scenes it carries, with a pencil to change it. Your
  stream key is never shown back to you.
- Everything about that destination stays on your computer, encrypted.

### Fixed

- A vertical stream could be running with the button still offering to start
  it, leaving no obvious way to stop.
- Stopping a vertical stream while it was still connecting could leave it
  stuck.
- Adding a destination without an active subscription said "Something went
  wrong" instead of explaining that the subscription was inactive.

## 0.1.0

First release. Windows only.

### Streaming

- A panel in OBS that signs you in through your browser, manages where your
  stream goes, and shows each platform's status while you are live.
- One upload reaches every platform you turn on, so adding platforms does not
  cost you extra upload speed.
- If your connection drops, your platforms stay live on your standby screen
  and the panel counts down how long you have to reconnect.
- Pressing Stop Streaming ends every platform straight away rather than
  leaving them on the standby screen, and the same happens if you quit OBS.
- Turning a platform on or off mid-stream asks first, then shows the row as
  applying until it takes effect. You do not have to stop streaming.
- A keyboard shortcut to end the stream everywhere.

### Vertical scenes

- Every scene gets a matching 9:16 version for TikTok, Reels and Shorts. It
  shares the same cameras and sources as your normal scenes, but you arrange
  them separately and choose which ones appear.
- Switching scenes uses the same transition on both, at the same moment,
  including any per-scene transition you have set.
- Arranging sources works the way it does in OBS: the same drag handles,
  alt-drag to crop, spacing guides, out-of-bounds shading, and a right-click
  menu for adding sources, transforms and ordering.
- The vertical sources list is its own panel, so it can sit beside the OBS
  one instead of being squeezed underneath.

### Destinations

- Accounts you have already added are shown rather than hidden, so the list
  no longer looks empty once you have added everything.
- A button to manage your connected accounts, which has to be done on the
  web.
- TikTok, Facebook Live and Facebook Reels fill in their server address and
  orientation for you, leaving only the stream key to paste.
- Your own server addresses and stream keys are remembered so the edit screen
  can show what a destination is set to, with a button to reveal the key.

### Privacy and security

- Your sign-in is encrypted on your computer using Windows' own protection,
  tied to your Windows account. Anything saved by an older version is
  upgraded the first time it is read.
- Sign-in details are sent only to DualStream, over a verified connection
  that refuses redirects, so they cannot be forwarded anywhere else.
