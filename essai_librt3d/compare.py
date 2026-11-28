"""Essai stepcode pour LibRT3D : compare la sortie de pmi_extract aux CSV
DraftWright-IO (*-characteristics.csv).

Comparaison par multiensembles de valeurs arrondies à 0,001 mm :
  - tolérances géométriques : valeur de zone (colonne Upper sans Nominal) ↔ TOL valeur_mm ;
  - cotes : (nominal, inférieur, supérieur) ↔ DIM.
Une ligne CSV par bulle (les instances répétées d'une même bulle sont fusionnées).

Usage : python compare.py sortie.csv reference-characteristics.csv
"""
import csv
import math
import sys
from collections import Counter


def r(x):
    """Arrondi à 0,001 ; None si vide ou NaN."""
    try:
        v = float(x)
    except (TypeError, ValueError):
        return None
    return None if math.isnan(v) else round(v, 3)


def load_extract(path):
    tols, dims = Counter(), Counter()
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            p = line.rstrip("\n").split(";")
            if p[0] == "TOL" and len(p) >= 7:
                tols[r(p[6])] += 1
            elif p[0] == "DIM" and len(p) >= 7:
                lo, up = r(p[5]), r(p[6])
                # Cote sans écart : seule la nominale compte.
                dims[(r(p[4]), lo, up) if lo is not None else (r(p[4]), None, None)] += 1
    return tols, dims


def load_reference(path):
    tols, dims, seen = Counter(), Counter(), set()
    with open(path, encoding="utf-8-sig") as f:
        for row in csv.DictReader(f):
            if row["Balloon"] in seen:
                continue
            seen.add(row["Balloon"])
            nom, up, lo = r(row["Nominal"]), r(row["Upper"]), r(row["Lower"])
            if nom is None and up is not None:
                tols[up] += 1
            elif nom is not None:
                if up is not None and lo is not None:
                    dims[(nom, lo, up)] += 1
                else:
                    dims[(nom, None, None)] += 1
    return tols, dims


def report(title, got, ref):
    common = sum((got & ref).values())
    print(f"{title} : {common}/{sum(ref.values())} valeurs de référence retrouvées"
          f" ({sum(got.values())} extraites)")
    missing, extra = ref - got, got - ref
    if missing:
        print("   absentes de l'extraction :", dict(missing))
    if extra:
        print("   en plus dans l'extraction :", dict(extra))


def report_dimensions(got, ref):
    """Cotes en deux temps : la nominale doit exister dans la référence ; les écarts ne
    sont comparés que s'ils sont écrits dans le STEP (sinon la référence applique la
    tolérance générale, absente du fichier par construction)."""
    ref_by_nominal = {}
    for (nom, lo, up), n in ref.items():
        ref_by_nominal.setdefault(nom, set()).add((lo, up))
    nominal_ok = bounds_ok = bounds_total = 0
    problems = []
    for (nom, lo, up), n in got.items():
        candidates = ref_by_nominal.get(nom)
        if candidates is None:
            problems.append(f"nominale {nom} absente de la référence (x{n})")
            continue
        nominal_ok += n
        if lo is not None:
            bounds_total += n
            if (lo, up) in candidates:
                bounds_ok += n
            else:
                problems.append(f"{nom} : écarts {lo}/{up} ≠ référence {sorted(candidates, key=str)}")
    extracted_nominals = {k[0] for k in got}
    general = sum(n for (nom, lo, up), n in ref.items() if nom not in extracted_nominals)
    print(f"Cotes : {nominal_ok}/{sum(got.values())} nominales extraites retrouvées dans la référence ;"
          f" écarts explicites {bounds_ok}/{bounds_total} identiques ;"
          f" {general} cotes de référence sans équivalent dans le STEP")
    for p in problems:
        print("   " + p)


if __name__ == "__main__":
    gt, gd = load_extract(sys.argv[1])
    rt, rd = load_reference(sys.argv[2])
    report("Tolérances géométriques", gt, rt)
    report_dimensions(gd, rd)
