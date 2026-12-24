# const

constはC4Rにおいて不変、コンパイル時処理、コンパイル時定数、コンパイル時評価などの意味を持ちます。

## コンパイル時定数 / コンパイル時評価

```cpp
const float π = 3.14159265;
const int absolute_answer = 11 + 31;
```

コンパイル時定数はコンパイル時に式が畳まれて定数だけがバイナリに保存されます。
そのため、実行時オーバーヘッドはありません。
mutにはできません。

<!-- ## コンパイル時関数

```cpp
const int y(int z) { return z * 2; };
const void ghost() { "Please don't steal my game!!!\n"; }

int x = y(2);
if const (__compile_time) {
    ghost();
}
ghost();
```
 -->

 <!-- いまいち上手く考えがまとまらない…… -->
 <!-- 今は考えない -->

## 即時実行

```cpp
int y = int getSquared(int x) {
    return x * x;
}(42);

print(f"{y}\n");

int z = getSquared(100);
f"{z}\n";
```

関数定義の末尾に()を付けることでその場で実行できます。
この即時実行は定義ではなくなって普通の式評価による実行の文になるので、セミコロンが必要です。
即時実行した後も普通の関数として使うこともできます。

注意: `int main()`を即時実行しないでください。

## 静的if文

```cpp
const bool debug = true;
const int version = 1;

if const (debug) {
    "We're on debugging\n";
}
else {
    "Release build\n";
}

if const (version >= 2) {
    "Update!\n";
}
else if const (version == 1) {
    "Initial release\n";
}
```

静的if文の条件式はコンパイル時に評価可能な式を受け付けます。
真のときはthen側のスコープを、偽のときはelse側のスコープを展開してバイナリにします。
elseは省略できます。else if constで条件を続けて書けます。
選ばれなかった側はコンパイル対象に含まれません。