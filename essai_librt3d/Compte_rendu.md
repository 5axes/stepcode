# Essai stepcode AP242 pour LibRT3D — 24/11/2026

## Objectif

Vérifier si stepcode (fork 5axes, commit `24783b44`) peut remplacer la relecture par expressions régulières de `StepPmiValueResolver.vb` pour les PMI qu'OpenCascade 7.9.3 lit mal :

- tolérances codées en entités complexes, lues à 0 ;
- valeurs en pouces non converties.

## Montage

| Élément | Valeur |
|---|---|
| Compilateur | VS 18 (MSVC v145), CMake 4.3.1 fourni avec VS, générateur « Visual Studio 18 2026 » x64 |
| Configuration | `-DSC_BUILD_SCHEMAS=ap242 -DSC_PYTHON_GENERATOR=OFF -DBUILD_SHARED_LIBS=OFF -DBUILD_STATIC_LIBS=ON` |
| Dossier de build | `stepcode\build-ap242` (ignoré par Git) |
| Code généré | 5719 fichiers C++ ; `sdai_ap242-static.lib` = 143 Mo ; build complet ≈ 15 min, sans erreur |
| Programme d'essai | `essai_librt3d\pmi_extract.cc`, ajouté par `-DSC_SDAI_ADDITIONAL_EXES_SRCS=…` ; exécutable statique de **11 Mo** |
| Comparaison | `essai_librt3d\compare.py` (sortie ↔ `*-characteristics.csv` de DraftWright-IO) |

Le programme n'utilise pas les classes générées. Il passe par le dictionnaire du schéma (`Registry::FindEntity`, `EntityDescriptor::IsA`) et lit les attributs par nom : c'est l'accès qu'une passerelle C++/CLI exposerait le plus simplement. Il ne contient aucune expression régulière.

Chemins suivis :

- **Tolérance géométrique** : `GEOMETRIC_TOLERANCE.magnitude` → `MEASURE_WITH_UNIT` → unité (`SI_UNIT` ou `CONVERSION_BASED_UNIT`, de façon récursive).
- **Cote** :
  - `DIMENSIONAL_CHARACTERISTIC_REPRESENTATION` → représentation → item « nominal value » ;
  - `PLUS_MINUS_TOLERANCE` → `TOLERANCE_VALUE` (`lower_bound`, `upper_bound`).

## Résultats sur les références DraftWright-IO

| Fichier | Tolérances géométriques | Cotes : nominales | Cotes : écarts écrits dans le STEP |
|---|---|---|---|
| NIST CTC-01 (mm) | **6/6** | **22/22** | **6/6** |
| NIST CTC-03 (pouces, entités complexes) | **14/14** | **22/22** | **8/8** |

- Sur CTC-03, `Flatness.1` est une entité complexe (`FLATNESS_TOLERANCE + GEOMETRIC_TOLERANCE + …_WITH_DEFINED_UNIT`), lue à 0 par OCCT. stepcode lit 0,005 inch, soit 0,127 mm.
- Le facteur pouce est lu directement dans `CONVERSION_BASED_UNIT('inch', 25.4 mm)`. Il n'est plus déduit des cylindres cotés.
- Les cotes angulaires sont converties en degrés (`CONVERSION_BASED_UNIT('DEGREE')`) : 60°, ±0,5°.
- Les cotes du CSV absentes de l'extraction (16 sur CTC-01, 35 sur CTC-03) portent des écarts de ±0,3, ±0,5 ou ±0,8. Ce sont les classes de la tolérance générale ISO 2768-m déclarée dans `answers.json` : par construction, ces écarts ne figurent pas dans le STEP.

## Robustesse et performances (56 fichiers de `Projet_Outil\Exemple`)

- **Aucun plantage**, quel que soit le schéma : AP242, AP203, AP214 (`AUTOMOTIVE_DESIGN`), `CONFIG_CONTROL_DESIGN`, ISO 13399.
- **Lecture complète en mémoire** : 5 000 instances ≈ 0,15–0,25 s ; 22 000 ≈ 0,7 s ; 46 000 ≈ 1,3 s ; `RG_DN100_4_Eng.step` (8,8 Mo, 79 500 instances) ≈ 2,5 s.
- **PMI sémantiques** : trouvées dans tous les AP242 NIST qui en contiennent, de 4 à 40 tolérances par fichier. Rien dans `ftc_08 …-tg`, qui n'a que des PMI graphiques.
- **Valeur de diagnostic** : stepcode signale de vrais défauts de conformité, par exemple `nist_ftc_11_asme1_ap242-e1.stp`, entité `#971 SURFACE_STYLE_RENDERING_WITH_PROPERTIES` sans `rendering_method` obligatoire.
- **Fichiers AP203/AP214 lus avec le schéma AP242** : erreurs du type « Reference to entity that is not a valid type for SELECT ». Pour les lire proprement, il faudrait compiler aussi ces schémas, ce qui augmente encore la taille.

## Particularités de l'API rencontrées (à reprendre dans une passerelle)

1. **Énumérations sans points.** `asStr()` rend `METRE` et `MILLI`, pas `.METRE.`.
2. **Caractère nul parasite.** La forme texte d'un attribut SELECT se termine par un `'\0'`.
3. **Attributs redéclarés.** Exemple : `items` de `SHAPE_DIMENSION_REPRESENTATION`. L'attribut d'origine est marqué « dérivé » ; la valeur se trouve dans `RedefiningAttr()`.
4. **Instances complexes.** Il faut parcourir la chaîne `STEPcomplex::head → sc` pour trouver un attribut. `IsA()` sur l'instance complexe couvre bien toutes les parties.
5. **Pas de lazy loader sous Windows.** `cllazyfile` n'est pas compilé pour `WIN32` (CMake : `if(NOT WIN32)`) : seule la lecture complète en mémoire est disponible.
6. **Lecture non stricte.** `STEPfile(registry, instances, "", false)` tolère les fichiers imparfaits.

## Conclusion

L'essai est concluant pour le besoin visé : toutes les valeurs PMI contrôlables sont justes, avec la bonne unité, y compris les deux cas qui obligent aujourd'hui `StepPmiValueResolver` à contourner OCCT.

Points à arbitrer avant une intégration (version mineure, par exemple 0.4.0) :

- **Taille** : + 11 Mo de binaire pour AP242 seul, plus 143 Mo de bibliothèque intermédiaire et ≈ 15 min de build. La bibliothèque serait à compiler une fois et à livrer dans `ThirdParty\`, comme OCCT.
- **Double lecture du fichier** : temps de lecture stepcode mesuré ci-dessus, pas encore comparé au temps d'ouverture OCCT du viewer. La lecture peut se faire en tâche de fond, après l'affichage.
- **Liaison stepcode ↔ OCCT** : les numéros `#n` de stepcode doivent être reliés aux étiquettes XDE d'OCCT. Ce point n'a pas été testé.
- **Schémas** : AP242 seul, ou aussi AP203/AP214 pour le diagnostic de conformité.
- **Non testé** : les ajustements `LIMITS_AND_FITS` (H7…), les références de datum et les modificateurs (Ⓜ, CZ…).
