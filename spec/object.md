# オブジェクト

この言語ではオブジェクトとそれに準ずる物として
- class
- struct
- enum
- namespace
があり、それぞれ違う特性を持ちます。

## class & struct

### class
classは、デフォルトでメンバーを隠し、
メソッドを持つことができます。

```cpp
class I {
    mut T value = 0;
    public void f() { "The pointer is a lie.\n"; }
}
```
C4Rでは、C言語時代からの横着的な型宣言&変数代入を消したので、
classのあとにセミコロンは不要です。(あっても空文として消えますが)

classとstructでは、
アクセス管理ラベルとアクセス管理キーワードの両方を使うことができます。

```cpp
class Cat {
public:
    mut int HP = 100;
    private int ID = 0xACE; // 管理権限のオーバーライドにより、IDはprivate
}
```

アクセス管理キーワードは**アクセス管理ラベルをオーバーライドします**。

アクセス管理ラベル:
- private
- public

アクセス管理キーワードは上記ラベルに加えて:
- friend
- foe

があります。
なお、アクセス管理ラベルをgotoラベルとして使用することはできません。

アクセス管理キーワード`friend`を使って例外的にprivate領域のメンバーをそのクラスに操作可能にできます。
`foe`は反対に、public領域であろうがメンバーを操作不能にします。(実用性は議論します)

コンストラクタ、デストラクタは明記されるまで生成されません。
コンストラクタは型名`<T>`の関数、
デストラクタは`~<T>`の関数とします。

コピーコンストラクタもデフォルトでは生成されません。
そのため、わざわざ書いてまで`T(U) = delete`、ではなく、
必要になるまで書かない、という安全手法が採用されています。

この明示の義務化により、
意図しないコピーやコンストラクト、
デストラクトを防止することができます。

```cpp
class Dog {
public:
    string name = "Lucky";
    Dog() {
        "Woof!\n";
    }

    ~Dog() {
        "Aww~...\n";
    }
}
```

### struct

structは、デフォルトでメンバーを公開し、
classと同様にメソッドを持つことができます。

```cpp
struct Cargo {
    mut int amount = 1;
    public int run() {
        "Brother, I think you picked a wrong language.\n";
        return 0;
    }
private:
    void call_to_chemist() {
        "Hey, bring me a blue one...\n";
    }
}
```

class同様、末尾のセミコロンは不要です。

### 可変/不変 法則

メンバーが`mut T`: 再代入が可能
メンバーが`T`: 再代入はできない
オブジェクトが`mut C`: インスタンスの再代入が可能
オブジェクトが`T`: インスタンスの再代入はできない

この可変/不変 法則はどこにでも適用されます。

## enum

enumは列挙型の変数や定数をまとめるために使われます。
メンバーはデフォルトで公開されます。

デフォルトのメンバーの型は`int`です。
```cpp
enum Color {
    red,
    green,
    blue
}
```
最後尾の要素のカンマは合法です。

型を指定することも、値を指定することもできます。
```cpp
enum Color : uint16 {
    red = 0xF00F,
    green = 0x0F0F,
    blue = 0x00FF,
    black = 0x000F,
    white = 0xFFFF
}
```

関数の型を入れることもできます。
```cpp
enum MathFunctions : function float {
    sin = var f(var x) { whatever },
    cos = var g(var x) { whatever },
    tan = var h(var x) { whatever },
}
```

アクセス管理ラベルおよびキーワードを使って制御することもできます。
```cpp
enum MathFunctions : function float {
    foe American;
    sin = var f(var x) { whatever },
    cos = var g(var x) { whatever },
    tan = var h(var x) { whatever },
}

class American {
    mut int the_seven_deadly_sins = 0;
    void greet() {
        "Welcome to America.\n";
    }

    American() {
        // Error: Unfortunately, they're foe.
        the_seven_deadly_sins = MathFunctions::sin(7.0);
        "I should have studied math more...\n";
    }
}
```

## namespace

namespaceは関数やクラス、変数などを格納して、
グローバル空間の汚染を防ぐために使います。

アクセス管理ラベルとキーワードを使ってアクセス管理も可能です。

```cpp

namespace N {
    mut float pi = 3.141592;
    void f() {
        "Good day!\n";
    }
} namespace N

N::pi = 3.0;
```

良く末尾に`// namespace <N>`と書かれることが多いので、
C4Rでは普通に書いてもいいことにします。(省略可能)

```cpp
{
    whatever
} namespace N
```
ということで後置文法も用意されました。

`::`は名前解決、`.`はメンバーアクセスとします。