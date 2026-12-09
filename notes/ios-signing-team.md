---
name: ios-signing-team
description: Sign and install the iOS app with the paid team set in ios/Local.xcconfig (gitignored), never the user's free personal team
metadata:
  type: feedback
---

Always sign TrailDash Link (`ios/`) with the paid development team whose ID is in `ios/Local.xcconfig` (`DEVELOPMENT_TEAM`, gitignored — the team, its owner and the bundle ID stay out of this public repo). The user asked on 2026-12-08 to use that team from now on; the user calls it by its owner's first name.

**Why:** the user's own team is a free account (apps expire after 7 days); the paid team's development profile includes the user's iPhone and is valid for a year.

**How to apply:** build with automatic signing and `-allowProvisioningUpdates` (Local.xcconfig supplies team + bundle ID); it picks that team's certificate, the only one in the keychain for it. Since 2026-12-09 the app has iCloud (car log sync): automatic signing registered an explicit App ID with iCloud + the container `iCloud.<bundle ID>` on that team and uses its own profile instead of the wildcard one. Don't set `CODE_SIGN_IDENTITY` explicitly (conflicts with automatic signing) and don't switch to manual signing (the team's profiles are Xcode-managed and get refused). Check `codesign -dvv` (TeamIdentifier must equal Local.xcconfig's DEVELOPMENT_TEAM, not the personal team), then `xcrun devicectl device install app --device <iPhone UDID>`.
