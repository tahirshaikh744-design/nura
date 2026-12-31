# Nura Language Support for Visual Studio Code

Syntax highlighting, bracket matching, comment toggling, indentation rules, and code snippets for `.nura` source files (`Nura v0.1.0-alpha`).

## Features

- File association for `*.nura`
- TextMate syntax highlighting (`source.nura`), including:
  - `//` line comments and recursive nestable `/* ... */` block comments
  - String (`"..."`) and character (`'...'`) literals with escape highlighting
  - Decimal, hexadecimal (`0x`), binary (`0b`), and floating-point literals
  - All Nura keywords, primitive types (`void`, `bool`, `u8`, `i32`, `i64`, `u32`, `u64`, `f32`, `f64`, `str`, `Arena`), PascalCase types, `Enum::Variant` paths, and built-in intrinsics
- Auto-closing brackets/quotes and `{` / `}` indentation rules
- Snippets: `fn`, `main`, `arena`, `struct`, `enum`, `for`, `test`, `importstd`

## Local Installation (Zero-Build)

Copy this `editors/vscode` directory into your VS Code extensions folder and reload VS Code:

### Windows (PowerShell)

```powershell
$Dest = Join-Path $env:USERPROFILE ".vscode\extensions\nura-lang"
New-Item -ItemType Directory -Path (Split-Path -Parent "$Dest") -Force | Out-Null
Copy-Item -Path "editors\vscode" -Destination "$Dest" -Recurse -Force
```

### Linux / macOS

```sh
mkdir -p "$HOME/.vscode/extensions"
rm -rf "$HOME/.vscode/extensions/nura-lang"
cp -R "editors/vscode" "$HOME/.vscode/extensions/nura-lang"
```

After copying, restart VS Code or run **Developer: Reload Window** from the Command Palette.
