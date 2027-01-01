# Build Runtell from source

You need Git, CMake 3.20 or newer and a C11 compiler.

## macOS

macOS 11 or newer on Apple Silicon. Macs with Intel processors are not supported. Skip either of
the first two commands if you already have the developer tools or CMake. The second uses Homebrew.

```sh
xcode-select --install
brew install cmake

git clone https://github.com/imorte/runtell.git
cd runtell
cmake -B build
cmake --build build
cmake --install build --prefix ~/.local
~/.local/bin/runtell --help
```

## Linux

x64 or arm64. Install the compiler, Git and CMake first.

| Distribution | Command |
| --- | --- |
| Debian, Ubuntu | `sudo apt install git cmake build-essential` |
| Fedora | `sudo dnf install git cmake gcc make` |
| Alpine | `sudo apk add git cmake build-base linux-headers` |

```sh
git clone https://github.com/imorte/runtell.git
cd runtell
cmake -B build
cmake --build build
cmake --install build --prefix ~/.local
~/.local/bin/runtell --help
```

## Windows

x64. Install [Git](https://git-scm.com/downloads/win) and
[Visual Studio](https://visualstudio.microsoft.com/downloads/) 2022 or newer with the workload
"Desktop development with C++", which includes CMake. The Build Tools for Visual Studio with the
same workload are enough. Then open "Developer PowerShell for VS" from the Start menu.

Keep the checkout separate from the installation. Start with no existing
`$HOME\runtell` folder so you can remove the installation safely.

```powershell
if (Test-Path "$HOME\runtell") { throw "$HOME\runtell already exists" }
git clone https://github.com/imorte/runtell.git runtell-src
Set-Location runtell-src
cmake -B build
cmake --build build --config Release
cmake --install build --config Release --prefix "$HOME\runtell"
& "$HOME\runtell\bin\runtell.exe" --help
```

The first command of CMake should print "Building for: Visual Studio". With another generator, such
as Ninja, Runtell cannot see what 32-bit programs do.

## Run the installed program

See [how to add Runtell to your PATH](../README.md#keep-runtell-on-your-path) and
[how to remove it](../README.md#remove-runtell).

To try the build without installing it, run `build/bin/runtell` on macOS or Linux.
Keep the `bin` and `lib` directories together. The program loads its observer from
`lib/runtell` next to `bin`.
