"""Writes tokens.txt: reference token ids from the Hugging Face tokenizers library. Usage: make_tokens.py tokenizer.json"""
import pathlib, sys
from tokenizers import Tokenizer
t = Tokenizer.from_file(sys.argv[1])
texts = ["Hello world!", "query: rental agreement", "The quick brown fox jumps over the lazy dog.", "عقد إيجار شقة سكنية", "السّلامُ عليكم", "Résumé – naïve café", "写真を見る", "Привет, мир",
         "file_name_2024-05-01.txt", "a  b   c", "ﬁne ﬂuffy ① Ⅳ", "price: 1,234.56 €", "x=y+z; // comment", "e-mail: a.b@example.org", "😀 smile", "مرحبا hello ١٢٣", "ABC def GHI", "don't stop"]
pathlib.Path(__file__).with_name("tokens.txt").write_text("".join(" ".join(map(str, t.encode(x).ids)) + "\t" + x + "\n" for x in texts), encoding="utf-8")
