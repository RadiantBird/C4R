# 実装計画

使うもの:
- C++
- xmake
- Clang
- LLVM


コンパイル手順:
1. プリプロセッサ
1. レキサーを通す
1. パーサーを通す
1. ASTを作る
1. LLVM IRにトランスパイル
1. LLVM IRをClang経由でバイナリにする

