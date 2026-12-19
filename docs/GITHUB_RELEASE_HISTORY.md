# Release history on GitHub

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
