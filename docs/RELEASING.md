# Releasing Fermata

Every push builds the apps in CI (Actions → "Build and test" → artifacts).

To publish a version: on GitHub, open Releases → **Draft a new release**, create a new tag such as
`v0.2` on `main`, and publish. CI builds that tag and attaches `Fermata-<version>-macOS.dmg` and
the Windows zip to the release (about 30 minutes). Pushing a `v*` tag from git does the same and
creates the release itself.

## Mac signing and notarization (one-time setup)

Without these secrets the Mac app is ad-hoc signed: it runs, but macOS asks once per version to
allow it (System Settings → Privacy & Security → Open Anyway). With them, CI signs with the
hardened runtime, notarizes with Apple and staples the ticket, so the app opens normally.

1. Join the [Apple Developer Program](https://developer.apple.com/programs/enroll/) (paid yearly;
   approval can take a day or two).
2. On your Mac, create a **Developer ID Application** certificate: Xcode → Settings → Accounts →
   select the team → Manage Certificates → **+** → Developer ID Application. (Only the account
   holder can create this type.)
3. In Keychain Access, find "Developer ID Application: …", right-click → Export, save as
   `Fermata.p12` and choose a password.
4. In Terminal: `base64 -i Fermata.p12 | pbcopy` copies the certificate as text.
5. Create an app-specific password at [account.apple.com](https://account.apple.com) → Sign-In and
   Security → App-Specific Passwords.
6. Find your Team ID at [developer.apple.com/account](https://developer.apple.com/account) →
   Membership details.
7. Add five repository secrets (GitHub → Settings → Secrets and variables → Actions):

| Secret | Value |
| --- | --- |
| `MACOS_CERTIFICATE` | the base64 text from step 4 |
| `MACOS_CERTIFICATE_PASSWORD` | the .p12 password from step 3 |
| `APPLE_ID` | your Apple Account email |
| `APPLE_TEAM_ID` | the 10-character Team ID |
| `APPLE_APP_SPECIFIC_PASSWORD` | the password from step 5 |

Delete `Fermata.p12` afterwards. The next CI run signs and notarizes the DMG
(`packaging/macos/package.sh`); notarization usually takes a few minutes.
