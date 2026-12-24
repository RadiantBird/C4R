# プリプロセス

プリプロセス過程はプリプロセッサによって行われ、
マクロ展開やプリプロセス命令の解釈結果を
コンパイラに伝える役目を持ちます。

プリプロセス命令:
- `#define`
- `#pragma`
- `#error`
- `#warning`

`#include`がない理由については[こちら](module.md)を参照してください。

## 例

マクロを使う:
```cpp
#define DOUBLE(x) ((x) * 2)
f"5 * 2 = {DOUBLE(5)}";
```

エラーを出す:
```cpp
if const (std::platform.value == std::platform::unknown) {
    #error "We ain't Java cannot run in this platform!\n";
}
```
(正確には、静的if文を使うので`#error`や`#warning`は静的関数に変換するようにするので、これもマクロ)