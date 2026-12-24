# Release history on GitHub

## v0.1.0-beta.2 (pre-release, 2026-12-24)

- Release: https://github.com/sameerFront/All2it/releases/tag/v0.1.0-beta.2
- Source: tag `v0.1.0-beta.2`, commit `b89b96ee25b3df394be2aac64e4feadf4ebce06f`
- Built by: https://github.com/sameerFront/All2it/actions/runs/51463389158
- Not code-signed

| File | SHA-256 |
|---|---|
| `All2it-v0.1.0-beta.2-linux-aarch64.AppImage` | `a0109a7dd0cba0ad18d4c814cca96c9eb639711d123d09c221c2986b8a59ce9c` |
| `All2it-v0.1.0-beta.2-linux-aarch64.deb` | `af19ebba2042f64c5cc1bd37cceb316a1150f9dadae311a3d2f5154d72fcb2c7` |
| `All2it-v0.1.0-beta.2-linux-aarch64.rpm` | `02e32c81e69c7aabf5b5c8e7a63ab651fb8ab36337c605fb70556b630a5fe907` |
| `All2it-v0.1.0-beta.2-linux-x86_64.AppImage` | `5e901be4e47ff778f69df9964657c7d02ecb5ccab846274307c255d11d9b819b` |
| `All2it-v0.1.0-beta.2-linux-x86_64.deb` | `e1e988a54ccc62cb1399e31b1b00d3c65ec26784c4366a586fe1c21fec1dd07a` |
| `All2it-v0.1.0-beta.2-linux-x86_64.rpm` | `a6b5c6f02659aec67b5a922576c17321418eb37a053921431e69ae58016f6da9` |
| `All2it-v0.1.0-beta.2-macos-universal.dmg` | `a5af84e56b121f01a5cd0c0928a85078cb283c69b1df9493e49a27594e41b34a` |
| `All2it-v0.1.0-beta.2-windows-arm64-portable.zip` | `b2444292f5fa3c4e5754aeb2eab0c60b00025a495916678424f3ec210f335fa1` |
| `All2it-v0.1.0-beta.2-windows-arm64.msi` | `2c3b3070f0e6020f76a1d3b667810ee1d576c0e90b8fbccb43a081190b7b828b` |
| `All2it-v0.1.0-beta.2-windows-x64-portable.zip` | `114024dcfe7877361c4daf9ce665c41eb5f7c42ea02556e2cdd45db348e0b279` |
| `All2it-v0.1.0-beta.2-windows-x64.msi` | `466ac574c1ffdc578a68a1e345bb7d855e0f22d992722654bf7c1bd077038369` |

The first attempt of the run published nothing, because GitHub had no free machine for the universal macOS build. Only that job and the publishing were run again.

## v0.1.0-beta.1 (pre-release, 2026-12-19)

- Release: https://github.com/sameerFront/All2it/releases/tag/v0.1.0-beta.1
- Source: tag `v0.1.0-beta.1`, commit `4d841bce458419db332f462af4cdee4613ebdf9c`
- Built by: https://github.com/sameerFront/All2it/actions/runs/50547558460 (workflow from commit `4009a33`)
- Not code-signed

| File | SHA-256 |
|---|---|
| `All2it-v0.1.0-beta.1-windows-x64.msi` | `7666d0b31b9f3e2831fa36836b95838ec470f9d56e783ce0eaa51fcf92cef448` |
| `All2it-v0.1.0-beta.1-windows-x64-portable.zip` | `a32121e844ce0a53620f2124aa857d073d4f175252038e16a58f8c8e63d81495` |

The first two runs published nothing. The first stopped because `unzip` is missing on the build machine. The second stopped because the installer made its Start menu entry only for the person installing. The tag was not moved: the workflow builds the tagged source and passes the installer setting `CPACK_WIX_INSTALL_SCOPE=perMachine` itself. To rebuild the same installer from the tag, pass that setting to `cpack`.
