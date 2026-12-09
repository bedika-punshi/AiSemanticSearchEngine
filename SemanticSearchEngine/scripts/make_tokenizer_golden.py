#!/usr/bin/env python3
"""Writes tests/data/tokenizer_golden.jsonl: reference token ids from the
HuggingFace `tokenizers` library for sentence-transformers/all-MiniLM-L6-v2.

The C++ unit test (TokenizerGolden) compares Tokenizer output with this file,
so the comparison runs in CI without Python.

Usage:  pip install tokenizers==0.21.*  &&  python3 scripts/make_tokenizer_golden.py
"""
import json
import os
import random

from tokenizers import Tokenizer

REPO = "sentence-transformers/all-MiniLM-L6-v2"
REVISION = "1110a243fdf4706b3f48f1d95db1a4f5529b4d41"
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tests", "data", "tokenizer_golden.jsonl")

HAND_WRITTEN = [
    # --- plain / casing ---
    "Hello world",
    "HELLO WORLD",
    "hElLo WoRlD",
    "The Quick Brown Fox Jumps Over The Lazy Dog.",
    "iPhone, eBay, McDonald's and macOS",
    "CamelCaseIdentifier snake_case_identifier kebab-case-identifier",
    "ALLCAPSWORDTHATISLONG",
    "a",
    "",
    "   ",
    "\t\n\r",
    # --- punctuation ---
    "Hello, world! How are you? I'm fine; thanks: really.",
    "Wait... what?!?! (seriously) [maybe] {never}",
    "email@example.com https://example.com/path?q=1&r=2#frag",
    "C++ and C# and F# are languages; so is Objective-C.",
    "1,234,567.89 + 3.14e-10 = ~42 % 100 $5 €7 £9 ¥3",
    "\"double quotes\" 'single quotes' `backticks`",
    "“curly quotes” ‘curly single’ «guillemets» ‹single›",
    "em—dash en–dash hyphen-minus ‐ ‑ ‒ ― minus − sign",
    "ellipsis… bullet • middle·dot section § pilcrow ¶",
    "¿Qué? ¡Sí! ¡¡Olé!!",
    "a/b\\c|d<e>f=g^h_i`j~k",
    "#hashtag @mention $cashtag &amp;",
    "...!!!???,,,;;;:::",
    "(((nested))) [[[brackets]]] {{{braces}}}",
    "Price:$100.00/month",
    "key=value;key2=value2",
    "foo.bar.baz()",
    "x->y; a::b; c->d()",
    "!@#$%^&*()_+-=[]{}|;':\",./<>?",
    # --- accents / diacritics ---
    "café naïve résumé façade coöperate",
    "Crème brûlée à la française",
    "Ångström Øresund Æsir straße",
    "São Paulo, Coração, Ação",
    "Dvořák, Škoda, Łódź, Kraków",
    "İstanbul ıstanbul ISTANBUL",
    "Zoë Brontë Noël",
    "Ñandú pingüino",
    "e\u0301 (e + combining acute) vs \u00e9 (precomposed)",
    "A\u030a vs \u00c5 vs \u212b (angstrom sign)",
    "ﬁ ligature ﬂ ﬀ ﬃ",
    "Ⅳ Roman numeral, ① circled one, ² superscript",
    "ＦＵＬＬＷＩＤＴＨ ｌｅｔｔｅｒｓ",
    # --- Greek / Cyrillic / other scripts ---
    "ΣΟΦΟΣ σοφός Σίσυφος",
    "Αλφα Βήτα Γάμμα",
    "Привет, мир! Ёлка",
    "Україна Київ",
    "مرحبا بالعالم",
    "שלום עולם",
    "नमस्ते दुनिया",
    "বাংলা ভাষা",
    "สวัสดีชาวโลก",
    "Xin chào thế giới",
    "Γειά σου Κόσμε",
    "ქართული ენა",
    "Հայերեն",
    "አማርኛ",
    # --- CJK ---
    "你好，世界！",
    "中文分词测试：自然语言处理",
    "日本語のテキストとカタカナ",
    "ひらがなだけ",
    "한국어 텍스트 처리",
    "漢字かな交じり文とEnglish mixed",
    "𠀀𠀁 extension B characters",
    "\U0002B820\U0002B8FF\U0002B920 boundary of extension E/F",
    "㐀㐁 extension A",
    "豈 更 compatibility ideographs",
    # --- emoji / symbols / unknown ---
    "I love 🍕 and 🎉!",
    "👨‍👩‍👧‍👦 family emoji with ZWJ",
    "🏳️‍🌈 flag sequence",
    "✓ ✗ ★ ☆ ♥ ♦",
    "→ ← ↑ ↓ ⇒ ⇔",
    "∑ ∫ √ ∞ ≈ ≠ ≤ ≥",
    "©®™",
    "𝔘𝔫𝔦𝔠𝔬𝔡𝔢 math alphanumerics",
    "xqzvjkwtyp gibberishwordsthatarenotinvocab",
    "supercalifragilisticexpialidocious",
    "pneumonoultramicroscopicsilicovolcanoconiosis",
    "a" * 99,
    "a" * 100,
    "a" * 101,
    "é" * 101,
    "word" + "x" * 150 + " short",
    # --- whitespace / control characters ---
    "tabs\tand\nnewlines\r\nand  double  spaces",
    "non\u00a0breaking\u00a0space",
    "zero\u200bwidth\u200bspace",
    "zero\u200cwidth\u200dnon-joiner",
    "soft\u00adhyphen",
    "bom\ufeffinside",
    "null\x00char",
    "bell\x07char and escape\x1bchar",
    "replacement \ufffd char",
    "line\u2028separator\u2029paragraph",
    "ideographic\u3000space",
    "em\u2003space thin\u2009space",
    "private use \ue000\uf8ff",
    "right-to-left\u200fmark left\u200emark",
    "combining only \u0301\u0302\u0303",
    # --- numbers / dates / code ---
    "2024-01-15T10:30:00Z",
    "+1 (555) 123-4567",
    "192.168.0.1:8080",
    "0x1F 0b1010 0o777 1_000_000",
    "v1.2.3-beta+build.5",
    "3½ cups, ¾ teaspoon",
    "int main() { return 0; }",
    "def f(x): return x**2  # square",
    "SELECT * FROM documents WHERE id = 42;",
    "<div class=\"main\">Hello</div>",
    "std::vector<std::string> names{\"a\", \"b\"};",
    "if (a && b || !c) { x += 1; }",
    "λx.x (lambda calculus)",
    "path/to/file.txt C:\\Users\\name\\file.docx",
    "user_name123 test_case_42",
    # --- long text ---
    " ".join(["The semantic search engine indexes documents and answers questions."] * 40),
    "Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do eiusmod tempor incididunt ut labore et "
    "dolore magna aliqua. Ut enim ad minim veniam, quis nostrud exercitation ullamco laboris nisi ut aliquip ex "
    "ea commodo consequat. Duis aute irure dolor in reprehenderit in voluptate velit esse cillum dolore eu "
    "fugiat nulla pariatur. Excepteur sint occaecat cupidatat non proident, sunt in culpa qui officia deserunt "
    "mollit anim id est laborum." * 5,
    "\n\n".join("Paragraph %d talks about vectors, FAISS and PostgreSQL." % i for i in range(60)),
    # --- realistic queries ---
    "how do I configure nginx as a reverse proxy?",
    "What's the difference between TCP and UDP?",
    "best practices for PostgreSQL indexing (GIN vs B-tree)",
    "why is my bash script failing with 'permission denied'",
    "Python 3.12 f-strings: f\"{x!r:>10}\"",
    "error: undefined reference to `vtable for Foo'",
    "can't connect to localhost:5432 — connection refused",
    "résumé tips for software engineers",
    "machine learning vs. deep learning",
    "Does Google index JavaScript-rendered pages?",
]

# Character pools for randomised strings (fixed seed => reproducible file).
POOLS = {
    "ascii_letters": "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ",
    "digits": "0123456789",
    "ascii_punct": "!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~",
    "accented": "àáâãäåæçèéêëìíîïñòóôõöøùúûüýÿÀÁÂÃÄÅÇÈÉÊËÌÍÎÏÑÒÓÔÕÖØÙÚÛÜÝßĀāĂăĄąĆćČčĎďĒēĘęĚěĞğİıŁłŃńŇňŐőŒœŘřŚśŞşŠšŤťŮůŰűŹźŻżŽž",
    "greek_cyr": "αβγδεζηθικλμνξοπρστυφχψωΑΒΓΔΕΖΗΘΙΚΛΜΝΞΟΠΡΣΤΥΦΧΨΩабвгдежзийклмнопрстуфхцчшщъыьэюяЁё",
    "cjk": "的一是不了人我在有他这中大来上国个到说们为子和你地出道也时年得就那要下以生会自着去之过家学对可她里后小么心多天而能好都然没日于起还发成事只作当想看文无开手十用主行方又如前所本见经头面公同三已老从动两长",
    "unicode_punct": "“”‘’«»‹›—–…·•¡¿§¶†‡‰′″‽⁇、。，！？：；（）【】《》「」『』",
    "symbols": "©®™°±×÷µ€£¥¢→←↑↓∞≈≠≤≥√∑∫★☆♥♦✓✗",
    "emoji": "😀😂🥲😍🤔👍🔥🎉🍕🚀💡🌍",
    "whitespace": " \t\n\u00a0\u2003\u3000",
    "controls": "\u200b\u200c\u200d\u00ad\ufeff\x01\x7f",
    "combining": "\u0300\u0301\u0302\u0303\u0308\u030a\u0327",
}


def random_strings(n, seed=1234):
    rng = random.Random(seed)
    names = list(POOLS)
    out = []
    for i in range(n):
        k = rng.randint(1, 4)
        chosen = rng.sample(names, k)
        length = rng.choice([3, 8, 15, 30, 60, 120])
        chars = []
        for _ in range(length):
            pool = POOLS[rng.choice(chosen)]
            chars.append(rng.choice(pool))
            if rng.random() < 0.15:
                chars.append(" ")
        out.append("".join(chars))
    return out


def main():
    tok = Tokenizer.from_pretrained(REPO, revision=REVISION)
    tok.no_truncation()
    tok.no_padding()
    texts = HAND_WRITTEN + random_strings(200)
    with open(OUT, "w", encoding="utf-8") as f:
        for text in texts:
            enc = tok.encode(text)  # includes [CLS] ... [SEP]
            f.write(json.dumps({"text": text, "ids": enc.ids}, ensure_ascii=True) + "\n")
    print("wrote %d cases to %s" % (len(texts), os.path.normpath(OUT)))


if __name__ == "__main__":
    main()
