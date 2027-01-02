"""Segment a canonical answer into output pieces (Barista-shaped).

Punctuation chars (.,:;?) are single pieces; other punctuation is also a
single piece; word runs are [a-z0-9-]+. Spaces are discarded (the UI joins
pieces with a space unless the piece is punctuation)."""
import re

PUNCT = set(".,:;?")
WORD_RE = re.compile(r"[a-z0-9-]+")

def segment_answer(text):
    pieces, buf = [], []
    for ch in text:
        if ch.isspace():
            if buf: pieces.append("".join(buf)); buf = []
        elif ch in PUNCT or (not ch.isalnum() and ch != "-"):
            if buf: pieces.append("".join(buf)); buf = []
            pieces.append(ch)
        else:
            buf.append(ch)
    if buf: pieces.append("".join(buf))
    return pieces

def is_punct_piece(piece):
    return len(piece) == 1 and piece in PUNCT
