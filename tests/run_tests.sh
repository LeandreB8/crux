#!/usr/bin/env bash
set -euo pipefail

echo "=== Tests Crux ==="

# 1. Version
out=$(./crux --version)
if [[ "$out" != crux* ]]; then
    echo "FAIL: sortie inattendue pour --version : $out"
    exit 1
fi
echo "PASS: crux --version ($out)"

# 2. Lexer sur examples/hello.crx
lex_hello=$(./crux lex examples/hello.crx)
echo "$lex_hello" | grep -q "OP           op"
echo "$lex_hello" | grep -q "I32          i32"
echo "$lex_hello" | grep -q "CONST        const"
echo "$lex_hello" | grep -q "VAR          var"
echo "$lex_hello" | grep -q "EQ_EQ        =="
echo "$lex_hello" | grep -q "ELSE         else"
echo "$lex_hello" | grep -q "EOF"
echo "PASS: crux lex examples/hello.crx"

# 3. Lexer sur examples/overview.crx
lex_overview=$(./crux lex examples/overview.crx)
echo "$lex_overview" | grep -q "MIXIN        mixin"
echo "$lex_overview" | grep -q "TYPE         type"
echo "$lex_overview" | grep -q "EXTEND       extend"
echo "$lex_overview" | grep -q "DOT_DOT      \.\."
echo "$lex_overview" | grep -q "QUESTION     ?"
echo "$lex_overview" | grep -q "BANG         !"
echo "$lex_overview" | grep -q "MEM          mem"
echo "$lex_overview" | grep -q "FLOAT_LIT    2.0"
echo "PASS: crux lex examples/overview.crx"

# 4. Parser sur examples/hello.crx
ast_hello=$(./crux parse examples/hello.crx)
echo "$ast_hello" | grep -q "Program (2 ops)"
echo "$ast_hello" | grep -q "OpDecl i32 add(i32 a, i32 b)"
echo "$ast_hello" | grep -q "OpDecl i32 main(List<String> args)"
echo "$ast_hello" | grep -q "ConstDecl i32 x"
echo "$ast_hello" | grep -q "VarDecl i32 res"
echo "$ast_hello" | grep -q "If"
echo "$ast_hello" | grep -q "Else:"
echo "PASS: crux parse examples/hello.crx"

# 5. Type Checker (Sema) : programme valide
./crux check examples/hello.crx | grep -q "OK"
echo "PASS: crux check examples/hello.crx"

# 6. Type Checker (Sema) : doit rejeter i32 + f64 (Règle 2 : zéro conversion implicite)
tmp_file=$(mktemp --suffix=.crx)
trap 'rm -f "$tmp_file"' EXIT

cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var i32 a = 5
    var f64 b = 2.5
    var f64 c = a + b
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter i32 + f64"
    exit 1
fi
echo "PASS: sema rejette i32 + f64 (typage strict)"

# 7. Type Checker (Sema) : doit rejeter la modification d'une const
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    const i32 x = 10
    x = 20
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter la modification d'une const"
    exit 1
fi
echo "PASS: sema rejette la modification d'une const"

# 8. End-to-end : crux run examples/hello.crx
run_hello=$(./crux run examples/hello.crx)
if [[ "$run_hello" != "Bonjour depuis Crux ! Resultat = 42" ]]; then
    echo "FAIL: sortie inattendue pour hello.crx : '$run_hello'"
    exit 1
fi
echo "PASS: crux run examples/hello.crx -> '$run_hello'"

# 9. End-to-end : boucle for (plage), cast explicite f64(x), fonction définie après main
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var i32 total = 0
    for (i32 i in 1..6) {
        total += double_val(i)
    }
    var f64 half = f64(total) / 2.0
    print("total={total} half={half}\n")
    return 0
}

op i32 double_val(i32 n) {
    return n * 2
}
EOF
run_loop=$(./crux run "$tmp_file")
if [[ "$run_loop" != "total=30 half=15" ]]; then
    echo "FAIL: sortie inattendue pour boucle+cast : '$run_loop'"
    exit 1
fi
echo "PASS: crux run (for 1..6, cast f64, ordre libre des op) -> '$run_loop'"

# 10. Phase 2.1 : Pointeurs explicites (*T, &x, *ptr = val, swap par pointeur)
cat > "$tmp_file" << 'EOF'
op void swap(*i32 a, *i32 b) {
    var i32 tmp = *a
    *a = *b
    *b = tmp
}

op i32 main(List<String> args) {
    var i32 x = 10
    var i32 y = 42
    swap(&x, &y)
    var *i32 ptr = &x
    *ptr += 1
    print("x={x} y={y}\n")
    return 0
}
EOF
run_ptr=$(./crux run "$tmp_file")
if [[ "$run_ptr" != "x=43 y=10" ]]; then
    echo "FAIL: sortie inattendue pour les pointeurs : '$run_ptr'"
    exit 1
fi
echo "PASS: crux run pointeurs (*T, &x, *ptr = val, swap) -> '$run_ptr'"

# 11. Phase 2.1 : doit rejeter &x sur une constante const
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    const i32 c = 5
    var *i32 p = &c
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter &c sur une const"
    exit 1
fi
echo "PASS: sema rejette &c sur une const"

# 12. Phase 2.1 : doit rejeter un pointeur *T non initialisé (garanti non-nul)
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var *i32 p
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter un pointeur *T non initialisé"
    exit 1
fi
echo "PASS: sema rejette un pointeur *T non initialisé"

# 13. Phase 2.2 : Null-Safety (?T, ?*T, none, else) end-to-end
cat > "$tmp_file" << 'EOF'
op ?i32 safe_div(i32 a, i32 b) {
    if (b == 0) {
        return none
    }
    return a / b
}

op i32 main(List<String> args) {
    var ?i32 a = safe_div(20, 4)
    var ?i32 b = safe_div(20, 0)
    var i32 r1 = a else -1
    var i32 r2 = b else 99

    var i32 fallback = 7
    var ?*i32 maybe_ptr = none
    var *i32 safe_ptr = maybe_ptr else &fallback
    var i32 r3 = *safe_ptr

    print("r1={r1} r2={r2} r3={r3}\n")
    return 0
}
EOF
run_opt=$(./crux run "$tmp_file")
if [[ "$run_opt" != "r1=5 r2=99 r3=7" ]]; then
    echo "FAIL: sortie inattendue pour Null-Safety : '$run_opt'"
    exit 1
fi
echo "PASS: crux run Null-Safety (?i32, ?*i32, none, else) -> '$run_opt'"

# 14. Phase 2.2 : doit rejeter `var i32 x = none`
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var i32 x = none
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter var i32 x = none"
    exit 1
fi
echo "PASS: sema rejette var i32 x = none"

# 15. Phase 2.2 : doit rejeter l'usage direct d'un ?i32 sans `else`
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var ?i32 x = 5
    var i32 y = x + 1
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter x + 1 sur ?i32"
    exit 1
fi
echo "PASS: sema rejette l'usage direct d'un ?i32 sans else"

# 16. Phase 2.2 : doit rejeter le déréférencement direct d'un ?*i32 sans `else`
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var ?*i32 p = none
    var i32 v = *p
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter *p sur ?*i32"
    exit 1
fi
echo "PASS: sema rejette *p sur ?*i32 sans else"

# 17. Phase 2.3 : Gestion d'erreurs (!T, error(), catch, propagation) end-to-end
cat > "$tmp_file" << 'EOF'
op !i32 divide(i32 a, i32 b) {
    if (b == 0) {
        return error("division par zero")
    }
    return a / b
}

op !i32 double_div(i32 a, i32 b) {
    var i32 q = divide(a, b) catch err {
        return err
    }
    return q * 2
}

op i32 main(List<String> args) {
    var i32 ok = double_div(20, 4) catch err {
        print("KO: {err}\n")
        return 1
    }
    var i32 bad = double_div(20, 0) catch err {
        print("ok={ok} err={err}\n")
        return 0
    }
    print("unreachable {bad}\n")
    return 1
}
EOF
run_err=$(./crux run "$tmp_file")
if [[ "$run_err" != "ok=10 err=division par zero" ]]; then
    echo "FAIL: sortie inattendue pour !T/catch : '$run_err'"
    exit 1
fi
echo "PASS: crux run gestion d'erreurs (!i32, error(), catch, propagation) -> '$run_err'"

# 18. Phase 2.3 : doit rejeter un appel !i32 sans catch
cat > "$tmp_file" << 'EOF'
op !i32 divide(i32 a, i32 b) {
    return a / b
}
op i32 main(List<String> args) {
    var i32 x = divide(10, 2)
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter un appel !i32 sans catch"
    exit 1
fi
echo "PASS: sema rejette un appel !i32 sans catch"

# 19. Phase 2.4 : enum + switch (exhaustif, default, entiers, ?Enum, !Enum) end-to-end
cat > "$tmp_file" << 'EOF'
op String describe(State s) {
    switch (s) {
        case State.Idle { return "idle" }
        case State.Running { return "run" }
        case State.Dead { return "dead" }
    }
    return "?"
}

op !State parse_code(i32 code) {
    switch (code) {
        case 0 { return State.Idle }
        case 1 { return State.Running }
        default { return error("code inconnu") }
    }
    return State.Dead
}

enum State {
    Idle,
    Running,
    Dead,
}

op i32 main(List<String> args) {
    var ?State maybe = none
    var State s1 = maybe else State.Idle
    var State s2 = parse_code(1) catch err {
        print("KO {err}\n")
        return 1
    }
    var bool same = s1 == s2
    var String d1 = describe(s1)
    var String d2 = describe(s2)
    print("{d1}-{d2}-{same}\n")
    return 0
}
EOF
run_enum=$(./crux run "$tmp_file")
if [[ "$run_enum" != "idle-run-false" ]]; then
    echo "FAIL: sortie inattendue pour enum+switch : '$run_enum'"
    exit 1
fi
echo "PASS: crux run enum + switch (exhaustif, int, ?Enum, !Enum) -> '$run_enum'"

# 20. Phase 2.4 : switch non exhaustif sur un enum sans default doit être rejeté
cat > "$tmp_file" << 'EOF'
enum State { Idle, Running, Dead }
op i32 main(List<String> args) {
    var State s = State.Idle
    switch (s) {
        case State.Idle { print("ok\n") }
        case State.Running { print("ok\n") }
    }
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter un switch non exhaustif sur enum"
    exit 1
fi
echo "PASS: sema rejette un switch non exhaustif sur enum"

# 21. Phase 2.4 : deux enums distincts sont incompatibles
cat > "$tmp_file" << 'EOF'
enum A { X }
enum B { X }
op i32 main(List<String> args) {
    var A a = A.X
    var B b = B.X
    if (a == b) {
        print("KO\n")
    }
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter A == B entre deux enums distincts"
    exit 1
fi
echo "PASS: sema rejette la comparaison entre deux enums distincts"

# 22. Phase 2.4 : case en double dans un switch doit être rejeté
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var i32 n = 1
    switch (n) {
        case 1 { print("a\n") }
        case 1 { print("b\n") }
        default { print("c\n") }
    }
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter un case en double"
    exit 1
fi
echo "PASS: sema rejette un case en double dans switch"

# 23. Phase 2.5 (Étape A) : CrxArena (mem { ... }) + CrxString (.len, +, ==, !=) end-to-end
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var String a = "Crux"
    var String b = "Lang"
    mem {
        var String full = a + "-" + b
        var bool same = full == "Crux-Lang"
        var bool diff = full != "Autre"
        var u64 n = full.len
        mem {
            var String inner = full + "!"
            print(inner)
        }
        print(" len={n} eq={same} neq={diff}\n")
    }
    return 0
}
EOF
run_mem=$(./crux run "$tmp_file")
if [[ "$run_mem" != "Crux-Lang! len=9 eq=true neq=true" ]]; then
    echo "FAIL: sortie inattendue pour mem+String : '$run_mem'"
    exit 1
fi
echo "PASS: crux run CrxArena (mem imbriqué) + CrxString (.len, +, ==, !=) -> '$run_mem'"

# 24. Phase 2.5 : propriété inconnue sur String doit être rejetée
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var String s = "hello"
    var u64 n = s.size
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter s.size sur String"
    exit 1
fi
echo "PASS: sema rejette une propriété inconnue sur String"

# 25. Phase 2.5 (Étape B) : Interpolation complète `{expr}` dans toute String (calcul, appel, .len, enum)
cat > "$tmp_file" << 'EOF'
enum State { Idle, Running }

op i32 triple(i32 x) {
    return x * 3
}

op i32 main(List<String> args) {
    mem {
        var i32 a = 4
        var State st = State.Running
        var String msg = "val={triple(a) + 2} state={st}"
        print("{msg} (len={msg.len})\n")
    }
    return 0
}
EOF
run_interp=$(./crux run "$tmp_file")
if [[ "$run_interp" != "val=14 state=Running (len=20)" ]]; then
    echo "FAIL: sortie inattendue pour interpolation : '$run_interp'"
    exit 1
fi
echo "PASS: crux run interpolation complète ({expr}, appel, enum, .len) -> '$run_interp'"

# 26. Phase 2.5 : Sema doit rejeter une variable inconnue dans `{...}`
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var String s = "bonjour {inconnue}"
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter {inconnue} dans une interpolation"
    exit 1
fi
echo "PASS: sema rejette une variable inconnue dans une interpolation"

# 27. Phase 2.5 : Sema doit rejeter un ?i32 non déballé dans `{...}`
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var ?i32 maybe = none
    var String s = "val={maybe}"
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter ?i32 non déballé dans une interpolation"
    exit 1
fi
echo "PASS: sema rejette un ?i32 non déballé dans une interpolation"

# 28. Phase 3.1 : POO (`type`, visibilité +/-, constructeur, méthodes, self., *Type, to_s()) end-to-end
cat > "$tmp_file" << 'EOF'
type Player {
    +const String name
    -var i32 hp = 100

    Player(String name, i32 hp) {
        self.name = name
        self.hp = hp
    }

    -op void clamp_hp() {
        if (self.hp < 0) {
            self.hp = 0
        }
    }

    +op void hit(i32 dmg) {
        self.hp -= dmg
        self.clamp_hp()
    }

    +op String to_s() {
        return "{self.name} ({self.hp} HP)"
    }
}

op void heal_ptr(*Player p) {
    p.hit(-10)
}

op i32 main(List<String> args) {
    mem {
        var Player p = Player("Alex", 50)
        p.hit(30)
        heal_ptr(&p)
        print("{p.name} -> {p}\n")
    }
    return 0
}
EOF
run_oop=$(./crux run "$tmp_file")
if [[ "$run_oop" != "Alex -> Alex (30 HP)" ]]; then
    echo "FAIL: sortie inattendue pour POO (type) : '$run_oop'"
    exit 1
fi
echo "PASS: crux run POO (type, +/-, ctor, self., *Type, to_s()) -> '$run_oop'"

# 29. Phase 3.1 : accès à un attribut privé depuis l'extérieur doit être rejeté
cat > "$tmp_file" << 'EOF'
type Secret {
    -var i32 code = 42
}
op i32 main(List<String> args) {
    var Secret s = Secret()
    var i32 x = s.code
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter l'accès à un attribut privé"
    exit 1
fi
echo "PASS: sema rejette l'accès à un attribut privé"

# 30. Phase 3.1 : modification d'un attribut +const depuis l'extérieur doit être rejetée
cat > "$tmp_file" << 'EOF'
type User {
    +const String name = "Alice"
}
op i32 main(List<String> args) {
    var User u = User()
    u.name = "Bob"
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter la modification d'un attribut +const"
    exit 1
fi
echo "PASS: sema rejette la modification d'un attribut +const"

# 31. Phase 3.1 : appel d'une méthode privée depuis l'extérieur doit être rejeté
cat > "$tmp_file" << 'EOF'
type Box {
    -op i32 secret() { return 1 }
}
op i32 main(List<String> args) {
    var Box b = Box()
    var i32 x = b.secret()
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter l'appel d'une méthode privée"
    exit 1
fi
echo "PASS: sema rejette l'appel d'une méthode privée"

# 32. Phase 3.1 : interpolation sur un type sans to_s() doit être rejetée
cat > "$tmp_file" << 'EOF'
type Empty {
    +var i32 x = 0
}
op i32 main(List<String> args) {
    var Empty e = Empty()
    print("{e}\n")
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter l'interpolation d'un type sans to_s()"
    exit 1
fi
echo "PASS: sema rejette l'interpolation d'un type sans to_s()"

# 33. Phase 3.2 : static (attributs/méthodes de classe) + introspection compile-time end-to-end
cat > "$tmp_file" << 'EOF'
type Player {
    +static const i32 MAX_HP = 100
    -static var i32 count = 0
    +const String name
    -var i32 hp

    Player(String name, i32 hp) {
        self.name = name
        self.hp = hp
        Player.count += 1
    }

    +static op Player guest() {
        return Player("Invite", Player.MAX_HP)
    }

    +static op i32 total() {
        return Player.count
    }

    +op String to_s() {
        return "{self.name}:{self.hp}"
    }
}

op i32 main(List<String> args) {
    mem {
        var Player p1 = Player.guest()
        var Player p2 = Player("Lea", 80)
        print("{p1}|{p2}|n={Player.total()}|{p1.type_name()}|fc={Player.field_count()}|f=[{Player.fields()}]|m=[{p1.methods()}]\n")
    }
    return 0
}
EOF
run_static=$(./crux run "$tmp_file")
if [[ "$run_static" != "Invite:100|Lea:80|n=2|Player|fc=2|f=[name, hp]|m=[guest, total, to_s]" ]]; then
    echo "FAIL: sortie inattendue pour static+introspection : '$run_static'"
    exit 1
fi
echo "PASS: crux run static + introspection -> '$run_static'"

# 34. Phase 3.2 : self interdit dans une méthode static
cat > "$tmp_file" << 'EOF'
type A {
    +var i32 x = 1
    +static op i32 bad() {
        return self.x
    }
}
op i32 main(List<String> args) {
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter self dans une méthode static"
    exit 1
fi
echo "PASS: sema rejette self dans une méthode static"

# 35. Phase 3.2 : accès à un attribut -static privé depuis l'extérieur doit être rejeté
cat > "$tmp_file" << 'EOF'
type Counter {
    -static var i32 n = 0
}
op i32 main(List<String> args) {
    var i32 x = Counter.n
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter l'accès à un attribut -static privé"
    exit 1
fi
echo "PASS: sema rejette l'accès à un attribut -static privé"

# 36. Phase 3.2 : appel d'une méthode static sur une instance doit être rejeté
cat > "$tmp_file" << 'EOF'
type Tool {
    +static op i32 ping() { return 1 }
}
op i32 main(List<String> args) {
    var Tool t = Tool()
    var i32 x = t.ping()
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter l'appel d'une méthode static sur une instance"
    exit 1
fi
echo "PASS: sema rejette l'appel d'une méthode static sur une instance"

# 37. Phase 3.3 : Héritage simple (`type B : A`, 2 niveaux, override, upcasting *Enfant -> *Parent, introspection)
cat > "$tmp_file" << 'EOF'
type Entity {
    +const String name
    +var i32 x = 5

    +op void move(i32 dx) {
        self.x += dx
    }

    +op String to_s() {
        return "Entity({self.name})"
    }
}

type Player : Entity {
    +var i32 hp = 100

    Player(String name, i32 hp) {
        self.name = name
        self.hp = hp
    }

    +op String to_s() {
        return "{self.name}@{self.x}({self.hp}HP)"
    }
}

type Boss : Player {
    +var i32 phase = 1

    Boss(String name, i32 hp, i32 phase) {
        self.name = name
        self.hp = hp
        self.phase = phase
    }
}

op void advance(*Entity e, i32 step) {
    e.move(step)
}

op i32 main(List<String> args) {
    mem {
        var Boss b = Boss("Draco", 500, 2)
        advance(&b, 10)
        b.move(3)
        print("{b}|p={b.phase}|fc={Boss.field_count()}|f=[{Boss.fields()}]|m=[{Boss.methods()}]\n")
    }
    return 0
}
EOF
run_inh=$(./crux run "$tmp_file")
if [[ "$run_inh" != "Draco@18(500HP)|p=2|fc=4|f=[name, x, hp, phase]|m=[move, to_s]" ]]; then
    echo "FAIL: sortie inattendue pour héritage simple : '$run_inh'"
    exit 1
fi
echo "PASS: crux run héritage simple (2 niveaux, upcasting, override, introspection) -> '$run_inh'"

# 38. Phase 3.3 : cycle d'héritage doit être rejeté
cat > "$tmp_file" << 'EOF'
type A : B { +var i32 a = 1 }
type B : A { +var i32 b = 2 }
op i32 main(List<String> args) { return 0 }
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter un cycle d'héritage"
    exit 1
fi
echo "PASS: sema rejette un cycle d'héritage"

# 39. Phase 3.3 : enfant ne peut pas accéder à un attribut privé du parent
cat > "$tmp_file" << 'EOF'
type Parent { -var i32 secret = 7 }
type Child : Parent {
    +op i32 steal() { return self.secret }
}
op i32 main(List<String> args) { return 0 }
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter l'accès enfant à un attribut privé du parent"
    exit 1
fi
echo "PASS: sema rejette l'accès enfant à un attribut privé du parent"

# 40. Phase 3.3 : redéfinition d'un attribut hérité doit être rejetée
cat > "$tmp_file" << 'EOF'
type Parent { +var i32 x = 1 }
type Child : Parent { +var i32 x = 2 }
op i32 main(List<String> args) { return 0 }
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter la redéfinition d'un attribut hérité"
    exit 1
fi
echo "PASS: sema rejette la redéfinition d'un attribut hérité"

# 41. Phase 3.4 : mixin + use + Comparable + Equatable end-to-end
cat > "$tmp_file" << 'EOF'
mixin Damageable {
    -var i32 hp = 100

    +op i32 get_hp() {
        return self.hp
    }

    +op void hit(i32 dmg) {
        self.hp -= dmg
    }
}

type Hero {
    use Damageable
    use Comparable
    +const String name

    Hero(String name, i32 hp) {
        self.name = name
        self.hp = hp
    }

    +op i32 cmp(Hero other) {
        return self.hp - other.hp
    }
}

type Color {
    use Equatable
    +var i32 r = 0
    +var i32 g = 0

    Color(i32 r, i32 g) {
        self.r = r
        self.g = g
    }

    +op bool eq(Color other) {
        return self.r == other.r && self.g == other.g
    }
}

op i32 main(List<String> args) {
    var Hero a = Hero("A", 80)
    var Hero b = Hero("B", 100)
    b.hit(30)
    var bool gt = a > b
    var bool neq = a != b
    var Color c1 = Color(10, 20)
    var Color c2 = Color(10, 20)
    var bool ceq = c1 == c2
    print("hp={b.get_hp()} gt={gt} neq={neq} ceq={ceq}\n")
    return 0
}
EOF
run_mx=$(./crux run "$tmp_file")
if [[ "$run_mx" != "hp=70 gt=true neq=true ceq=true" ]]; then
    echo "FAIL: sortie inattendue pour mixin+Comparable+Equatable : '$run_mx'"
    exit 1
fi
echo "PASS: crux run mixin + use + Comparable + Equatable -> '$run_mx'"

# 42. Phase 3.4 : use Comparable sans méthode cmp() doit être rejeté
cat > "$tmp_file" << 'EOF'
type Score {
    use Comparable
    +var i32 v = 0
}
op i32 main(List<String> args) { return 0 }
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter use Comparable sans cmp()"
    exit 1
fi
echo "PASS: sema rejette use Comparable sans méthode cmp()"

# 43. Phase 3.4 : opérateur '<' sur un type Equatable (non Comparable) doit être rejeté
cat > "$tmp_file" << 'EOF'
type Color {
    use Equatable
    +var i32 r = 0
    +op bool eq(Color other) { return self.r == other.r }
}
op i32 main(List<String> args) {
    var Color a = Color()
    var Color b = Color()
    var bool bad = a < b
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter '<' sur un type Equatable"
    exit 1
fi
echo "PASS: sema rejette '<' sur un type seulement Equatable"

# 44. Phase 3.4 : '==' sur un type sans Equatable/Comparable doit être rejeté
cat > "$tmp_file" << 'EOF'
type Point { +var i32 x = 0 }
op i32 main(List<String> args) {
    var Point a = Point()
    var Point b = Point()
    var bool bad = a == b
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter '==' sur un type sans Equatable"
    exit 1
fi
echo "PASS: sema rejette '==' sur un type sans Equatable ni Comparable"

# 45. Phase 3.5 : extend sur i32, String et sur un type utilisateur end-to-end
cat > "$tmp_file" << 'EOF'
extend i32 {
    +op bool is_even() {
        return self % 2 == 0
    }

    +op i32 add_val(i32 k) {
        return self + k
    }
}

extend String {
    +op String shout() {
        return self + "!"
    }
}

type Point {
    +var i32 x = 0
    +var i32 y = 0

    Point(i32 x, i32 y) {
        self.x = x
        self.y = y
    }
}

extend Point {
    +op i32 manhattan() {
        return self.x + self.y
    }
}

op i32 main(List<String> args) {
    mem {
        var i32 n = 6
        var String hi = "Crux"
        var Point p = Point(3, 4)
        print("{n.is_even()}|{n.add_val(4)}|{hi.shout()}|{p.manhattan()}\n")
    }
    return 0
}
EOF
run_ext=$(./crux run "$tmp_file")
if [[ "$run_ext" != "true|10|Crux!|7" ]]; then
    echo "FAIL: sortie inattendue pour extend : '$run_ext'"
    exit 1
fi
echo "PASS: crux run extend (i32, String, Point) -> '$run_ext'"

# 46. Phase 3.5 : extend redéfinissant une méthode existante sur un type doit être rejeté
cat > "$tmp_file" << 'EOF'
type Box {
    +op i32 val() { return 1 }
}
extend Box {
    +op i32 val() { return 2 }
}
op i32 main(List<String> args) { return 0 }
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter une méthode en double dans extend"
    exit 1
fi
echo "PASS: sema rejette une méthode en double dans extend"

# 47. Phase 3.6 (Étape 1) : List<T>, Stack<T>, Queue<T>, indexation, for-in, main(args)
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    mem {
        var List<i32> nums = List<i32>()
        nums.push(10)
        nums.push(2)
        nums.push(30)
        nums[1] = 20

        var i32 sum = 0
        for (i32 n in nums) {
            sum += n
        }

        var Stack<String> st = Stack<String>()
        st.push("first")
        st.push("second")
        var String top = st.pop() else "empty"
        var String next = st.peek() else "empty"

        var Queue<i32> q = Queue<i32>()
        q.push(1)
        q.push(2)
        var i32 q1 = q.pop() else -1
        var i32 q2 = q.pop() else -1
        var i32 q3 = q.pop() else -1

        var bool has_args = args.len >= 1
        print("sum={sum}|top={top}|next={next}|q={q1},{q2},{q3}|empty={q.is_empty()}|args={has_args}\n")
    }
    return 0
}
EOF
run_col=$(./crux run "$tmp_file")
if [[ "$run_col" != "sum=60|top=second|next=first|q=1,2,-1|empty=true|args=true" ]]; then
    echo "FAIL: sortie inattendue pour List/Stack/Queue : '$run_col'"
    exit 1
fi
echo "PASS: crux run List<T> + Stack<T> + Queue<T> + for-in + main(args) -> '$run_col'"

# 48. Phase 3.6 : push d'un mauvais type dans List<i32> doit être rejeté
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var List<i32> nums = List<i32>()
    nums.push("bad")
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter nums.push(\"bad\") sur List<i32>"
    exit 1
fi
echo "PASS: sema rejette push() d'un mauvais type sur List<i32>"

# 49. Phase 3.6 : for (f64 x in List<i32>) doit être rejeté
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var List<i32> nums = List<i32>()
    for (f64 x in nums) {
        print("{x}\n")
    }
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter for (f64 x in List<i32>)"
    exit 1
fi
echo "PASS: sema rejette un mauvais type de variable dans for-in"

# 50. Phase 3.6 (Étape 2) : Dict<K, V> et Set<T> end-to-end (hachage, get/?V, remove, doublons)
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    mem {
        var Dict<String, i32> scores = Dict<String, i32>()
        scores.set("Alice", 10)
        scores.set("Bob", 25)
        scores.set("Alice", 42)
        var i32 a = scores.get("Alice") else -1
        var i32 missing = scores.get("Zoe") else -1
        var bool rem_ok = scores.remove("Bob")
        var bool has_bob = scores.has("Bob")

        var Set<i32> ids = Set<i32>()
        var bool add1 = ids.add(7)
        var bool add2 = ids.add(7)
        var bool add3 = ids.add(9)
        var bool has7 = ids.has(7)
        var bool rem7 = ids.remove(7)

        print("a={a}|m={missing}|dlen={scores.len}|rem={rem_ok}|hb={has_bob}|s={add1},{add2},{add3},{has7},{rem7}|slen={ids.len}\n")
    }
    return 0
}
EOF
run_dict=$(./crux run "$tmp_file")
if [[ "$run_dict" != "a=42|m=-1|dlen=1|rem=true|hb=false|s=true,false,true,true,true|slen=1" ]]; then
    echo "FAIL: sortie inattendue pour Dict/Set : '$run_dict'"
    exit 1
fi
echo "PASS: crux run Dict<String, i32> + Set<i32> -> '$run_dict'"

# 51. Phase 3.6 : Dict<f64, i32> (clé flottante non hashable) doit être rejeté
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var Dict<f64, i32> bad = Dict<f64, i32>()
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter Dict<f64, i32>"
    exit 1
fi
echo "PASS: sema rejette Dict<f64, i32> (clé non hashable)"

# 52. Phase 3.6 : mauvais type de clé dans Dict.set() doit être rejeté
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var Dict<String, i32> d = Dict<String, i32>()
    d.set(123, 1)
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter d.set(123, 1) sur Dict<String, i32>"
    exit 1
fi
echo "PASS: sema rejette un mauvais type de clé dans Dict.set()"

# 53. Phase 3.7 : I/O de base (`fs.write`, `fs.exists`, `fs.read`, `input()`, gestion d'erreur catch)
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    mem {
        var String path = "/tmp/crux_io_test_file.txt"
        fs.write(path, "hello-crux") catch err {
            print("write err: {err}\n")
            return 1
        }
        var bool ex = fs.exists(path)
        var String content = fs.read(path) catch err {
            print("read err: {err}\n")
            return 1
        }
        var String line = input() catch err {
            print("input err: {err}\n")
            return 1
        }
        var String missing = fs.read("/tmp/crux_does_not_exist_999.txt") catch err {
            print("ex={ex}|c={content}|in={line}|miss=caught\n")
            return 0
        }
        print("unreachable {missing}\n")
    }
    return 1
}
EOF
run_io=$(echo "BonjourCrux" | ./crux run "$tmp_file")
rm -f /tmp/crux_io_test_file.txt
if [[ "$run_io" != "ex=true|c=hello-crux|in=BonjourCrux|miss=caught" ]]; then
    echo "FAIL: sortie inattendue pour fs+input : '$run_io'"
    exit 1
fi
echo "PASS: crux run I/O (fs.write, fs.exists, fs.read, input(), catch) -> '$run_io'"

# 54. Phase 3.7 : fs.read() sans catch doit être rejeté
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var String s = fs.read("a.txt")
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter fs.read() sans catch"
    exit 1
fi
echo "PASS: sema rejette fs.read() sans catch"

# 55. Phase 4.1 : Système de modules `import` (multi-fichiers + import en diamant sans doublon)
mod_dir=$(mktemp -d)
cat > "$mod_dir/common.crx" << 'EOF'
type Vec2 {
    +var i32 x = 0
    +var i32 y = 0
    Vec2(i32 x, i32 y) {
        self.x = x
        self.y = y
    }
}
EOF
cat > "$mod_dir/math_utils.crx" << 'EOF'
import "common.crx"

op i32 vec_sum(Vec2 v) {
    return v.x + v.y
}
EOF
cat > "$mod_dir/app.crx" << 'EOF'
import common
import "math_utils.crx"

op i32 main(List<String> args) {
    var Vec2 v = Vec2(19, 23)
    var i32 s = vec_sum(v)
    print("sum={s}\n")
    return 0
}
EOF
run_mod=$(./crux run "$mod_dir/app.crx")
rm -rf "$mod_dir"
if [[ "$run_mod" != "sum=42" ]]; then
    echo "FAIL: sortie inattendue pour import multi-fichiers : '$run_mod'"
    exit 1
fi
echo "PASS: crux run import multi-fichiers (diamant, déduplication) -> '$run_mod'"

# 56. Phase 4.1 : import d'un module introuvable doit échouer proprement
cat > "$tmp_file" << 'EOF'
import "module_qui_nexiste_pas.crx"
op i32 main(List<String> args) { return 0 }
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: crux aurait dû rejeter un import inexistant"
    exit 1
fi
echo "PASS: crux rejette un import introuvable"

# 57. Phase 4.2 : FFI C (`extern "C"` avec libm `-lm` sur examples/ffi_math.crx)
run_ffi_math=$(./crux run examples/ffi_math.crx -lm)
if [[ "$run_ffi_math" != "hypot=5 sqrt=9 pow=1024" ]]; then
    echo "FAIL: sortie inattendue pour ffi_math.crx : '$run_ffi_math'"
    exit 1
fi
echo "PASS: crux run examples/ffi_math.crx -lm -> '$run_ffi_math'"

# 58. Phase 4.2 : FFI C avec une bibliothèque C externe custom + String.cstr (*u8 zéro copie)
ffi_dir=$(mktemp -d)
cat > "$ffi_dir/clib.c" << 'EOF'
#include <stdint.h>
#include <string.h>
int32_t clib_count_a(const uint8_t *s) {
    int32_t n = 0;
    for (size_t i = 0; s[i] != '\0'; i++) {
        if (s[i] == 'a') n++;
    }
    return n;
}
EOF
gcc -std=c11 -O2 -c "$ffi_dir/clib.c" -o "$ffi_dir/clib.o"
cat > "$ffi_dir/app.crx" << 'EOF'
extern "C" {
    op i32 clib_count_a(*u8 s)
}

op i32 main(List<String> args) {
    var String word = "banana"
    var i32 n = clib_count_a(word.cstr)
    print("a_count={n}\n")
    return 0
}
EOF
run_ffi_c=$(./crux run "$ffi_dir/app.crx" "$ffi_dir/clib.o")
rm -rf "$ffi_dir"
if [[ "$run_ffi_c" != "a_count=3" ]]; then
    echo "FAIL: sortie inattendue pour FFI C custom + .cstr : '$run_ffi_c'"
    exit 1
fi
echo "PASS: crux run extern \"C\" + lib C custom + String.cstr -> '$run_ffi_c'"

# 59. Phase 5 : Serveur LSP intégré (`crux lsp`) — initialize, diagnostics, completion, hover
lsp_out=$(python3 - << 'PYEOF'
import json, subprocess

def pack(obj):
    data = json.dumps(obj).encode('utf-8')
    return f"Content-Length: {len(data)}\r\n\r\n".encode('utf-8') + data

src = "enum State { Idle, Running }\nop i32 main(List<String> args) {\n    var i32 a = 1\n    var f64 b = 2.0\n    var f64 c = a + b\n    var State s = State.\n    return 0\n}\n"

payload = b"".join([
    pack({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}}),
    pack({"jsonrpc": "2.0", "method": "textDocument/didOpen", "params": {"textDocument": {"uri": "file:///test.crx", "text": src}}}),
    pack({"jsonrpc": "2.0", "id": 2, "method": "textDocument/completion", "params": {"textDocument": {"uri": "file:///test.crx"}, "position": {"line": 5, "character": 24}}}),
    pack({"jsonrpc": "2.0", "id": 3, "method": "textDocument/hover", "params": {"textDocument": {"uri": "file:///test.crx"}, "position": {"line": 0, "character": 7}}}),
    pack({"jsonrpc": "2.0", "id": 4, "method": "textDocument/documentSymbol", "params": {"textDocument": {"uri": "file:///test.crx"}}}),
    pack({"jsonrpc": "2.0", "id": 5, "method": "textDocument/formatting", "params": {"textDocument": {"uri": "file:///test.crx"}}}),
    pack({"jsonrpc": "2.0", "id": 6, "method": "shutdown", "params": None}),
    pack({"jsonrpc": "2.0", "method": "exit", "params": None}),
])

res = subprocess.run(["./crux", "lsp"], input=payload, stdout=subprocess.PIPE, check=True)
out = res.stdout.decode("utf-8")
assert "publishDiagnostics" in out, "Missing publishDiagnostics"
assert "Idle" in out and "Running" in out, "Missing enum completion"
assert "enum State" in out, "Missing hover info"
assert '"name":"main"' in out, "Missing documentSymbol"
assert '"newText":' in out, "Missing formatting edit"
print("LSP_OK")
PYEOF
)
if [[ "$lsp_out" != "LSP_OK" ]]; then
    echo "FAIL: test crux lsp échoué : '$lsp_out'"
    exit 1
fi
echo "PASS: crux lsp (initialize, diagnostics, completion, hover, outline, formatting)"

# 60. Phase 5 : Formateur automatique `crux fmt` (indentation 4 espaces + `else` sur nouvelle ligne)
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
if (true) {
print("a\n")
} else {
print("b\n")
}
return 0
}
EOF
./crux fmt "$tmp_file" >/dev/null
grep -q "^    if (true) {" "$tmp_file"
grep -q "^    else {" "$tmp_file"
grep -q "^        print(\"a\\\\n\")" "$tmp_file"
echo "PASS: crux fmt formate indentation 4 espaces et coupe '} else {'"

# 61. Phase 6.1 : Paramètres par défaut (fonctions, méthodes, static, extend, constructeurs, optionnels)
cat > "$tmp_file" << 'EOF'
op i32 add(i32 a, i32 b = 10, i32 c = 100) {
    return a + b + c
}

op String greet(String name = "monde", ?i32 count = none) {
    var i32 n = count else 1
    return "{name}:{n}"
}

type Box {
    +var i32 w = 0
    +var i32 h = 0

    Box(i32 w = 5, i32 h = 10) {
        self.w = w
        self.h = h
    }

    +op i32 area(i32 scale = 1) {
        return self.w * self.h * scale
    }

    +static op i32 default_score(i32 bonus = 7) {
        return 40 + bonus
    }
}

extend i32 {
    +op i32 bump(i32 delta = 1) {
        return self + delta
    }
}

op i32 main(List<String> args) {
    mem {
        var i32 s1 = add(1)
        var i32 s2 = add(1, 2)
        var i32 s3 = add(1, 2, 3)
        var String g1 = greet()
        var String g2 = greet("Crux")
        var String g3 = greet("Crux", 3)
        var Box b1 = Box()
        var Box b2 = Box(2)
        var Box b3 = Box(2, 3)
        var i32 n = 41
        print("{s1},{s2},{s3}|{g1},{g2},{g3}|{b1.area()},{b2.area(2)},{b3.area()}|{Box.default_score()},{Box.default_score(2)}|{n.bump()},{n.bump(9)}\n")
    }
    return 0
}
EOF
run_def=$(./crux run "$tmp_file")
if [[ "$run_def" != "111,103,6|monde:1,Crux:1,Crux:3|50,40,6|47,42|42,50" ]]; then
    echo "FAIL: paramètres par défaut attendu '111,103,6|monde:1,Crux:1,Crux:3|50,40,6|47,42|42,50', obtenu '$run_def'"
    exit 1
fi
echo "PASS: paramètres par défaut (fonctions, méthodes, static, extend, constructeurs, ?T)"

# 62. Phase 6.1 : paramètre obligatoire après paramètre par défaut doit être rejeté
cat > "$tmp_file" << 'EOF'
op i32 bad(i32 a = 1, i32 b) {
    return a + b
}
op i32 main(List<String> args) {
    return bad(1, 2)
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: parser aurait dû rejeter un paramètre obligatoire après un paramètre par défaut"
    exit 1
fi
echo "PASS: parser rejette un paramètre obligatoire après un paramètre par défaut"

# 63. Phase 6.1 : type de valeur par défaut incompatible et arité invalide rejetés par sema
cat > "$tmp_file" << 'EOF'
op i32 bad_type(i32 a = "texte") {
    return a
}
op i32 main(List<String> args) {
    return bad_type()
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter une valeur par défaut de type incompatible"
    exit 1
fi

cat > "$tmp_file" << 'EOF'
op i32 need_one(i32 a, i32 b = 2) {
    return a + b
}
op i32 main(List<String> args) {
    return need_one()
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter un appel sans argument obligatoire"
    exit 1
fi

cat > "$tmp_file" << 'EOF'
op i32 need_one(i32 a, i32 b = 2) {
    return a + b
}
op i32 main(List<String> args) {
    return need_one(1, 2, 3)
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema aurait dû rejeter un appel avec trop d'arguments"
    exit 1
fi
echo "PASS: sema rejette valeur par défaut incompatible et arité invalide"

# 64. Phase 6.2 : Résolution `import std/<module>` (CRUX_STD_PATH + erreur si introuvable)
std_tmp_dir=$(mktemp -d /tmp/crux_std_XXXXXX)
cat > "$std_tmp_dir/demo.crx" << 'EOF'
op i32 std_magic(i32 x = 21) {
    return x * 2
}
EOF
cat > "$tmp_file" << 'EOF'
import std/demo

op i32 main(List<String> args) {
    print("{std_magic()},{std_magic(5)}\n")
    return 0
}
EOF
run_std=$(CRUX_STD_PATH="$std_tmp_dir" ./crux run "$tmp_file")
rm -rf "$std_tmp_dir"
if [[ "$run_std" != "42,10" ]]; then
    echo "FAIL: import std/demo attendu '42,10', obtenu '$run_std'"
    exit 1
fi

cat > "$tmp_file" << 'EOF'
import std/module_inexistant
op i32 main(List<String> args) { return 0 }
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: crux aurait dû rejeter import std/module_inexistant"
    exit 1
fi
echo "PASS: résolution import std/<module> (succès et erreur module introuvable)"

# 65. Phase 6.3 : Bibliothèque standard `std/math` (sans -lm manuel)
cat > "$tmp_file" << 'EOF'
import std/math

op i32 main(List<String> args) {
    var bool pi_ok = Math.PI > 3.14 && Math.PI < 3.15
    var bool e_ok = Math.E > 2.71 && Math.E < 2.72
    var f64 a = Math.abs(-4.5)
    var f64 mn = Math.min(3.0, 7.0)
    var f64 mx = Math.max(3.0, 7.0)
    var f64 cl = Math.clamp(15.0, 0.0, 10.0)
    var f64 sq = Math.sqrt(81.0)
    var f64 pw = Math.pow(2.0, 8.0)
    var f64 s0 = Math.sin(0.0)
    var f64 c0 = Math.cos(0.0)
    var f64 fl = Math.floor(3.9)
    var f64 ce = Math.ceil(3.1)
    var i32 ai = Math.abs_i32(-12)
    var i32 ci = Math.clamp_i32(-5, 0, 100)
    print("{pi_ok},{e_ok}|{a},{mn},{mx},{cl}|{sq},{pw},{s0},{c0},{fl},{ce}|{ai},{ci}\n")
    return 0
}
EOF
run_math=$(./crux run "$tmp_file")
if [[ "$run_math" != "true,true|4.5,3,7,10|9,256,0,1,3,4|12,0" ]]; then
    echo "FAIL: std/math attendu 'true,true|4.5,3,7,10|9,256,0,1,3,4|12,0', obtenu '$run_math'"
    exit 1
fi
echo "PASS: std/math (PI, E, abs, min, max, clamp, sqrt, pow, sin, cos, floor, ceil)"

# 66. Phase 6.4 : Bibliothèque standard `std/time` (`now_ms`, `now_ns`, `sleep_ms`, `Stopwatch`)
cat > "$tmp_file" << 'EOF'
import std/time

op i32 main(List<String> args) {
    var Stopwatch sw = Stopwatch()
    var i64 t0 = now_ns()
    var i64 m0 = now_ms()
    sleep_ms(15)
    var i64 t1 = now_ns()
    var i64 m1 = now_ms()
    var i64 el_ms = sw.elapsed_ms()
    var i64 el_ns = sw.elapsed_ns()
    sw.reset()
    var i64 after_reset = sw.elapsed_ms()
    var bool ok = (t1 > t0) && (m1 >= m0) && (el_ms >= 10) && (el_ns >= 10000000) && (after_reset < el_ms)
    print("{ok}\n")
    return 0
}
EOF
run_time=$(./crux run "$tmp_file")
if [[ "$run_time" != "true" ]]; then
    echo "FAIL: std/time attendu 'true', obtenu '$run_time'"
    exit 1
fi
echo "PASS: std/time (now_ms, now_ns, sleep_ms, Stopwatch)"

# 67. Phase 6.5 : Bibliothèque standard `std/random` (Rng xorshift64, range, next_f64, seed par défaut)
cat > "$tmp_file" << 'EOF'
import std/time
import std/random

op i32 main(List<String> args) {
    var Rng r1 = Rng(12345)
    var Rng r2 = Rng(12345)
    var bool det_ok = (r1.next_u64() == r2.next_u64()) && (r1.next_u64() == r2.next_u64())

    var bool range_ok = true
    var bool f64_ok = true
    for (i32 i in 0..100) {
        var i64 v = r1.range(10, 20)
        if (v < 10 || v > 20) {
            range_ok = false
        }
        var f64 f = r1.next_f64()
        if (f < 0.0 || f >= 1.0) {
            f64_ok = false
        }
    }

    var Rng r_auto = Rng()
    var bool auto_ok = r_auto.next_u64() != 0
    print("{det_ok},{range_ok},{f64_ok},{auto_ok}\n")
    return 0
}
EOF
run_rng=$(./crux run "$tmp_file")
if [[ "$run_rng" != "true,true,true,true" ]]; then
    echo "FAIL: std/random attendu 'true,true,true,true', obtenu '$run_rng'"
    exit 1
fi
echo "PASS: std/random (Rng xorshift64, range, next_f64, déduplication import std/time)"

# 68. Phase 6.6 : Méthodes natives sur String (sans import)
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    mem {
        var String empty = ""
        var String raw = "  Crux-Lang  \n"
        var String t = raw.trim()
        var bool c1 = t.contains("Crux")
        var bool c2 = t.contains("Rust")
        var bool sw = t.starts_with("Crux")
        var bool ew = t.ends_with("Lang")
        var List<String> parts = "a,b,c".split(",")
        var i32 n = "42".parse_i32() catch err { return 1 }
        var bool bad_caught = false
        var i32 bad = "abc".parse_i32() catch err {
            bad_caught = true
        }
        var f64 f = "3.5".parse_f64() catch err { return 1 }
        print("{empty.is_empty()},{t.is_empty()}|{t}|{c1},{c2},{sw},{ew}|{parts.len}:{parts[0]}-{parts[1]}-{parts[2]}|{n},{bad_caught},{bad},{f}\n")
    }
    return 0
}
EOF
run_str=$(./crux run "$tmp_file")
if [[ "$run_str" != "true,false|Crux-Lang|true,false,true,true|3:a-b-c|42,true,0,3.5" ]]; then
    echo "FAIL: méthodes natives String attendu 'true,false|Crux-Lang|true,false,true,true|3:a-b-c|42,true,0,3.5', obtenu '$run_str'"
    exit 1
fi
echo "PASS: méthodes natives sur String (is_empty, trim, contains, starts_with, ends_with, split, parse_i32, parse_f64)"

# 69. Phase 6.7 : Bibliothèque standard `std/os` (`Os.env`, `Os.cwd`, `Os.exec`, `Os.exit`)
cat > "$tmp_file" << 'EOF'
import std/os

op i32 main(List<String> args) {
    mem {
        var String val = Os.env("CRUX_TEST_VAR") else "absent"
        var String miss = Os.env("CRUX_VAR_INEXISTANTE_999") else "absent"
        var String dir = Os.cwd()
        var bool is_abs = dir.starts_with("/")
        var i32 ok_rc = Os.exec("true")
        var i32 fail_rc = Os.exec("false")
        print("{val}|{miss}|{is_abs}|{ok_rc},{fail_rc}\n")
        Os.exit(0)
        print("UNREACHABLE\n")
    }
    return 1
}
EOF
run_os=$(CRUX_TEST_VAR="bonjour" ./crux run "$tmp_file")
if [[ "$run_os" != "bonjour|absent|true|0,1" ]]; then
    echo "FAIL: std/os attendu 'bonjour|absent|true|0,1', obtenu '$run_os'"
    exit 1
fi
echo "PASS: std/os (env, cwd, exec, exit)"

# 70. Phase 7.1 : Mode `--release` (`crux run --release`, `crux build --release`)
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    mem {
        var List<i32> xs = List<i32>()
        for (i32 i in 0..1000) {
            xs.push(i)
        }
        var i64 sum = 0
        for (i32 i in 0..1000) {
            sum += i64(xs[u64(i)])
        }
        print("{sum}\n")
    }
    return 0
}
EOF
run_rel1=$(./crux run --release "$tmp_file")
run_rel2=$(./crux run "$tmp_file" --release)
if [[ "$run_rel1" != "499500" || "$run_rel2" != "499500" ]]; then
    echo "FAIL: mode --release attendu '499500', obtenu '$run_rel1' / '$run_rel2'"
    exit 1
fi
rel_bin="${tmp_file%.crx}"
./crux build --release "$tmp_file" >/dev/null
rel_out=$("$rel_bin")
rm -f "$rel_bin"
if [[ "$rel_out" != "499500" ]]; then
    echo "FAIL: crux build --release attendu '499500', obtenu '$rel_out'"
    exit 1
fi
echo "PASS: mode --release (crux run --release et crux build --release)"

# 71. Phase 7.2 : Optimisations Codegen C (constant folding, crx_str_join 1-buffer, static inline)
cat > "$tmp_file" << 'EOF'
op i32 square(i32 x) {
    return x * x
}

op i32 main(List<String> args) {
    mem {
        var i32 folded = (10 + 20) * 3 - 6
        var bool bfold = (2 < 5) && !false
        var String msg = "a={folded},b={bfold},sq={square(5)}"
        print("{msg}\n")
    }
    return 0
}
EOF
c_opt=$(./crux emit-c "$tmp_file")
if [[ "$c_opt" != *"int32_t folded = 84;"* ]]; then
    echo "FAIL: constant folding entier non détecté dans emit-c"
    exit 1
fi
if [[ "$c_opt" != *"bool bfold = true;"* ]]; then
    echo "FAIL: constant folding booléen non détecté dans emit-c"
    exit 1
fi
if [[ "$c_opt" != *"crx_str_join("* ]]; then
    echo "FAIL: interpolation 1-buffer (crx_str_join) non détectée dans emit-c"
    exit 1
fi
if [[ "$c_opt" != *"static inline int32_t square("* ]]; then
    echo "FAIL: static inline sur op non détecté dans emit-c"
    exit 1
fi
run_opt=$(./crux run "$tmp_file")
if [[ "$run_opt" != "a=84,b=true,sq=25" ]]; then
    echo "FAIL: codegen optimisé attendu 'a=84,b=true,sq=25', obtenu '$run_opt'"
    exit 1
fi
echo "PASS: optimisations Codegen C (constant folding, crx_str_join, print 0-alloc, static inline)"

# 72. Phase 7.3 : Pool d'arènes + realloc collections + audit zéro fuite AddressSanitizer / UBSan
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var u64 total_len = 0
    for (i32 i in 0..1000) {
        mem {
            var String s = "iter-{i}-crux-arena-pool"
            var List<String> parts = s.split("-")
            total_len += parts.len
        }
    }
    mem {
        var List<i32> xs = List<i32>()
        var Stack<i32> st = Stack<i32>()
        var Queue<i32> q = Queue<i32>()
        var Dict<String, i32> d = Dict<String, i32>()
        var Set<i32> set = Set<i32>()
        for (i32 i in 0..5000) {
            xs.push(i)
            st.push(i)
            q.push(i)
            set.add(i)
            if (i < 500) {
                var String k = "k{i}"
                d.set(k, i * 2)
            }
        }
        var i32 v = d.get("k42") else -1
        print("{total_len}|{xs.len}|{st.len}|{q.len}|{set.len}|{v}\n")
    }
    return 0
}
EOF
run_asan=$(./crux run "$tmp_file" -fsanitize=address,undefined)
if [[ "$run_asan" != "5000|5000|5000|5000|5000|84" ]]; then
    echo "FAIL: audit ASan/UBSan attendu '5000|5000|5000|5000|5000|84', obtenu '$run_asan'"
    exit 1
fi
echo "PASS: pool d'arènes + collections realloc + audit zéro fuite (ASan/UBSan)"

# 73. Phase 7.4 : List.reserve() + parse_i32 rapide (positif, négatif, overflow rejeté)
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    mem {
        var List<i32> xs = List<i32>()
        xs.reserve(128)
        for (i32 i in 0..100) {
            xs.push(i)
        }
        var i32 a = "12345".parse_i32() catch err { return 1 }
        var i32 b = "-42".parse_i32() catch err { return 1 }
        var bool ovf = false
        var i32 c = "999999999999".parse_i32() catch err {
            ovf = true
        }
        print("{xs.len}|{xs[99]}|{a},{b},{ovf},{c}\n")
    }
    return 0
}
EOF
run_res=$(./crux run "$tmp_file")
if [[ "$run_res" != "100|99|12345,-42,true,0" ]]; then
    echo "FAIL: List.reserve/parse_i32 attendu '100|99|12345,-42,true,0', obtenu '$run_res'"
    exit 1
fi
echo "PASS: List.reserve() et parse_i32 ASCII rapide (signes + overflow)"

# 73. Phase 8.1 : Modern diagnostics (source snippet, ^~~~, Levenshtein hints, warnings, panic-mode recovery)
cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var i32 score = 10
    var i32 x = scroe
    return 0
}
EOF
diag_out=$(./crux check "$tmp_file" 2>&1 || true)
echo "$diag_out" | grep -q "error: undefined variable 'scroe'"
echo "$diag_out" | grep -q -- "-->"
echo "$diag_out" | grep -q "did you mean 'score'?"

cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var i32 a = 5
    var f64 b = a
    return 0
}
EOF
diag_cast=$(./crux check "$tmp_file" 2>&1 || true)
echo "$diag_cast" | grep -q "explicit cast"

cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var i32 unused_var = 42
    var i32 _ignored = 1
    return 0
}
EOF
diag_warn=$(./crux check "$tmp_file" 2>&1)
echo "$diag_warn" | grep -q "warning: unused variable 'unused_var'"
if echo "$diag_warn" | grep -q "unused variable '_ignored'"; then
    echo "FAIL: _ignored should not trigger an unused variable warning"
    exit 1
fi

cat > "$tmp_file" << 'EOF'
op i32 main(List<String> args) {
    var i32 a =
    var i32 b =
    return 0
}
EOF
diag_rec=$(./crux check "$tmp_file" 2>&1 || true)
err_lines=$(echo "$diag_rec" | grep -c "^error:" || true)
if [[ "$err_lines" -lt 2 ]]; then
    echo "FAIL: parser recovery should report both syntax errors, got $err_lines"
    exit 1
fi
echo "PASS: modern diagnostics (snippets, Levenshtein hints, cast help, warnings, parser recovery)"

# 74. Phase 8.1 : CLI unknown command check (before missing file check)
cli_err=$(./crux examples/overview.crx 2>&1 || true)
echo "$cli_err" | grep -q "error: unknown command 'examples/overview.crx'"
echo "$cli_err" | grep -q "did you mean 'crux run examples/overview.crx'"
cli_missing=$(./crux run 2>&1 || true)
echo "$cli_missing" | grep -q "error: missing .crx file for command 'run'"
echo "PASS: CLI unknown command and missing file diagnostics"

# 75. Phase 8.3 : User-defined generics (type Box<T>, Pair<A, B>, op max_val<T>, nested Box<Box<i32>>, List<Box<i32>>)
cat > "$tmp_file" << 'EOF'
type Box<T> {
    +var T value

    Box(T value) {
        self.value = value
    }

    +op T get() {
        return self.value
    }

    +op void set(T v) {
        self.value = v
    }

    +op String to_s() {
        return "Box({self.value})"
    }
}

type Pair<A, B> {
    +var A first
    +var B second

    Pair(A first, B second) {
        self.first = first
        self.second = second
    }

    +op String to_s() {
        return "({self.first}, {self.second})"
    }
}

op T max_val<T>(T a, T b) {
    if (a > b) {
        return a
    }
    return b
}

op T identity<T>(T x) {
    return x
}

op i32 main(List<String> args) {
    var Box<i32> bi = Box<i32>(42)
    bi.set(99)
    var Box<String> bs = Box<String>("Crux")
    var Box<Box<i32>> nested = Box<Box<i32>>(bi)
    var Pair<String, i32> p = Pair<String, i32>("age", 21)
    var i32 m1 = max_val<i32>(10, 25)
    var f64 m2 = max_val<f64>(3.5, 1.2)
    var String id = identity<String>("ok")
    var List<Box<i32>> boxes = List<Box<i32>>()
    boxes.push(bi)
    print("{bi}|{bs}|{nested.get().get()}|{p}|{m1}|{m2}|{id}|{boxes[0].get()}\n")
    return 0
}
EOF
gen_out=$(./crux run "$tmp_file")
if [[ "$gen_out" != "Box(99)|Box(Crux)|99|(age, 21)|25|3.5|ok|99" ]]; then
    echo "FAIL: user generics expected 'Box(99)|Box(Crux)|99|(age, 21)|25|3.5|ok|99', got '$gen_out'"
    exit 1
fi

# Reject wrong generic type argument count
cat > "$tmp_file" << 'EOF'
type Box<T> {
    +var T value
    Box(T value) { self.value = value }
}
op i32 main(List<String> args) {
    var Box<i32, f64> bad = Box<i32, f64>(1)
    return 0
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: mono should reject Box<i32, f64> (wrong type arg count)"
    exit 1
fi
echo "PASS: user-defined generics (monomorphization: Box<T>, Pair<A, B>, op<T>, nested, List<Box<i32>>)"

# 76. Phase 8.4 : Function types (`op Ret(P1, P2)`), lambdas, and named function values
cat > "$tmp_file" << 'EOF'
op i32 apply(op i32(i32) f, i32 x) {
    return f(x)
}

op i32 square(i32 n) {
    return n * n
}

op bool filter_count(List<i32> xs, op bool(i32) pred) {
    var i32 count = 0
    for (i32 x in xs) {
        if (pred(x)) {
            count += 1
        }
    }
    return count == 2
}

op i32 main(List<String> args) {
    var op i32(i32) triple = op i32(i32 n) { return n * 3 }
    var i32 r1 = apply(triple, 7)
    var i32 r2 = apply(op i32(i32 n) { return n + 10 }, 5)
    var i32 r3 = apply(square, 6)
    var List<i32> nums = List<i32>()
    nums.push(1)
    nums.push(4)
    nums.push(7)
    nums.push(10)
    var bool ok = filter_count(nums, op bool(i32 v) { return v % 2 == 0 })
    print("{r1}|{r2}|{r3}|{ok}\n")
    return 0
}
EOF
lam_out=$(./crux run "$tmp_file")
if [[ "$lam_out" != "21|15|36|true" ]]; then
    echo "FAIL: lambdas expected '21|15|36|true', got '$lam_out'"
    exit 1
fi

# Reject mismatched function signature
cat > "$tmp_file" << 'EOF'
op i32 apply(op i32(i32) f, i32 x) { return f(x) }
op i32 main(List<String> args) {
    var i32 r = apply(op bool(i32 n) { return n > 0 }, 5)
    return r
}
EOF
if ./crux check "$tmp_file" >/dev/null 2>&1; then
    echo "FAIL: sema should reject mismatched function type signature"
    exit 1
fi
echo "PASS: function types (op Ret(Params)), lambdas, and named function values"

# 77. Phase 8.5a : std/json (is_valid, get_string/i64/f64/bool/raw, escape, quote)
cat > "$tmp_file" << 'EOF'
import std/json

op i32 main(List<String> args) {
    var String doc = "\{\"name\":\"Crux\",\"ver\":8,\"pi\":3.14,\"ok\":true,\"meta\":\{\"lang\":\"crx\"\}\}"
    var bool v1 = Json.is_valid(doc)
    var bool v2 = Json.is_valid("\{\"bad\": \}")
    var String name = Json.get_string(doc, "name") else "?"
    var i64 ver = Json.get_i64(doc, "ver") else -1
    var f64 pi = Json.get_f64(doc, "pi") else 0.0
    var bool ok = Json.get_bool(doc, "ok") else false
    var String meta = Json.get_raw(doc, "meta") else "\{\}"
    var String lang = Json.get_string(meta, "lang") else "?"
    var String q = Json.quote("a\"b")
    print("{v1},{v2}|{name}|{ver}|{pi}|{ok}|{lang}|{q}\n")
    return 0
}
EOF
json_out=$(./crux run "$tmp_file")
if [[ "$json_out" != "true,false|Crux|8|3.14|true|crx|\"a\\\"b\"" ]]; then
    echo "FAIL: std/json expected 'true,false|Crux|8|3.14|true|crx|\"a\\\"b\"', got '$json_out'"
    exit 1
fi
echo "PASS: std/json (is_valid, get_string/i64/f64/bool/raw, escape, quote)"

# 78. Phase 8.5b : std/net (TcpListener + TcpStream loopback round-trip on 127.0.0.1:0)
cat > "$tmp_file" << 'EOF'
import std/net

op i32 main(List<String> args) {
    var TcpListener srv = TcpListener.bind("127.0.0.1", 0) catch err {
        print("bind err: {err}\n")
        return 1
    }
    var i32 port = srv.local_port()
    var TcpStream client = TcpStream.connect("127.0.0.1", port) catch err {
        print("connect err: {err}\n")
        return 1
    }
    var TcpStream peer = srv.accept() catch err {
        print("accept err: {err}\n")
        return 1
    }
    var i64 sent = client.write("ping-crux") catch err { return 1 }
    var String req = peer.read(64) catch err { return 1 }
    var i64 _rep = peer.write("pong:{req}") catch err { return 1 }
    var String resp = client.read(64) catch err { return 1 }
    client.close()
    peer.close()
    srv.close()
    print("{sent}|{req}|{resp}\n")
    return 0
}
EOF
net_out=$(./crux run "$tmp_file")
if [[ "$net_out" != "9|ping-crux|pong:ping-crux" ]]; then
    echo "FAIL: std/net expected '9|ping-crux|pong:ping-crux', got '$net_out'"
    exit 1
fi
echo "PASS: std/net (TcpListener + TcpStream loopback round-trip)"

# 79. Phase 8.5c : std/thread (Thread.spawn + join + Mutex synchronization)
cat > "$tmp_file" << 'EOF'
import std/thread

type Shared {
    +static var i32 counter = 0
    +static var Mutex lock = Mutex()
}

op void worker() {
    for (i32 i in 0..5000) {
        Shared.lock.lock()
        Shared.counter += 1
        Shared.lock.unlock()
    }
}

op i32 main(List<String> args) {
    var Thread t1 = Thread.spawn(worker) catch err { return 1 }
    var Thread t2 = Thread.spawn(op void() {
        for (i32 i in 0..5000) {
            Shared.lock.lock()
            Shared.counter += 1
            Shared.lock.unlock()
        }
    }) catch err { return 1 }
    t1.join()
    t2.join()
    Shared.lock.destroy()
    print("counter={Shared.counter}\n")
    return 0
}
EOF
thr_out=$(./crux run "$tmp_file")
if [[ "$thr_out" != "counter=10000" ]]; then
    echo "FAIL: std/thread expected 'counter=10000', got '$thr_out'"
    exit 1
fi
echo "PASS: std/thread (Thread.spawn, lambda thread, join, Mutex synchronization)"

echo "=== Tous les tests sont passés ==="
