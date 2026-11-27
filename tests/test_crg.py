def test_unicode_case_folding_special_equivalences():
    # Default Unicode simple folding is locale-independent and includes the
    # final/ordinary Greek sigma and long-s equivalence classes.
    r = run("-i", "σ", input="Σ\nσ\nς\nx\n")
    assert r.returncode == 0 and r.stdout == "Σ\nσ\nς\n"
    r = run("-i", "s", input="s\nS\nſ\nx\n")
    assert r.returncode == 0 and r.stdout == "s\nS\nſ\n"


def test_unicode_case_folding_supplementary_plane():
    # Deseret capital and small letters are outside the BMP.
    r = run("-i", "𐐨", input="𐐀\n𐐨\nA\n")
    assert r.returncode == 0 and r.stdout == "𐐀\n𐐨\n"


def test_simple_folding_does_not_expand_scalars():
    # Simple folding remains one-scalar-to-one-scalar; full expansions such as
    # sharp-s -> "ss" are intentionally not applied.
    r = run("-i", "ss", input="SS\nß\n")
    assert r.returncode == 0 and r.stdout == "SS\n"
