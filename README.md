# C4R

Windows x64 では、C++23 に対応した MSVC、Windows SDK、MSVC ランタイムと xmake が必要です。Visual Studio または Build Tools の「C++ によるデスクトップ開発」をインストールしてください。LLVM は別途システムにインストールする必要はありません。

リポジトリのルートで Windows PowerShell 5.1 以降を使い、次を実行します。セットアップは LLVM 21.1.8 を公式リリースからダウンロードし、`toolchain/llvm` に展開します。Windows 標準の `tar.exe` が必要です。

```powershell
.\setup.ps1
xmake
xmake run c4r
```

サンプル入力からカレントディレクトリに `output.ll` と `output.exe` が生成されます。出力先は `xmake run c4r "path\output.ll" "path\output.exe"` のように指定できます。コンパイラ本体は `build/windows/x64/<mode>/c4r.exe` の配置を基準にツールチェーンを探します。
