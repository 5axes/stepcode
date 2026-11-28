// =============================================================================
//  pmi_extract.cc — Essai stepcode pour LibRT3D (24/11/2026)
// -----------------------------------------------------------------------------
//  But : vérifier qu'une lecture « schéma AP242 » par stepcode retrouve les
//  valeurs PMI qu'OpenCascade 7.9.3 lit mal (tolérances à 0 sur entités
//  complexes, cotes non converties des pouces), sans aucune expression
//  régulière sur le texte du fichier.
//
//  Le programme est volontairement générique : il n'utilise pas les classes
//  générées (SdaiGeometric_tolerance…) mais le dictionnaire du schéma
//  (EntityDescriptor) et les attributs par nom, ce qui est le mode d'accès
//  qu'une passerelle C++/CLI exposerait le plus simplement.
//
//  Sortie (stdout, CSV séparé par ';') :
//    TOL;#id;type;nom;valeur_brute;unite;valeur_mm
//    DIM;#id;type;nom;nominal_mm;inferieur_mm;superieur_mm;unite
//  Diagnostics sur stderr.
//
//  Usage : pmi_extract_sdai_ap242.exe fichier.stp > sortie.csv
// =============================================================================

extern void SchemaInit( class Registry & );   // généré par exp2cxx pour AP242

#include "cleditor/STEPfile.h"
#include "clstepcore/sdai.h"
#include "clstepcore/STEPattribute.h"
#include "clstepcore/STEPcomplex.h"
#include "clstepcore/ExpDict.h"
#include "clstepcore/Registry.h"
#include "clutils/errordesc.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

// Gestionnaire d'instances global : sert à résoudre les références « #n »
// lues dans la forme texte des attributs SELECT et des agrégats.
InstMgr * g_instances = nullptr;

// Descripteurs du schéma, résolus une fois au démarrage.
Registry * g_registry = nullptr;

/// <summary>Comparaison de chaînes insensible à la casse (noms EXPRESS).</summary>
bool sameName( const char * a, const char * b ) {
    if( !a || !b ) {
        return false;
    }
    return _stricmp( a, b ) == 0;
}

/// <summary>Parties d'une instance : la chaîne des entités d'une instance
/// complexe « (A() B() C()) », ou l'instance elle-même.</summary>
std::vector<SDAI_Application_instance *> parts( SDAI_Application_instance * inst ) {
    std::vector<SDAI_Application_instance *> result;
    if( !inst ) {
        return result;
    }
    if( inst->IsComplex() ) {
        STEPcomplex * c = dynamic_cast<STEPcomplex *>( inst );
        for( STEPcomplex * p = c ? c->head : nullptr; p; p = p->sc ) {
            result.push_back( p );
        }
    }
    if( result.empty() ) {
        result.push_back( inst );
    }
    return result;
}

/// <summary>Noms d'entités d'une instance, joints par « + » (ex. pour une
/// tolérance complexe « Flatness_tolerance+Geometric_tolerance »).</summary>
std::string typeNames( SDAI_Application_instance * inst ) {
    std::string s;
    for( SDAI_Application_instance * p : parts( inst ) ) {
        if( !s.empty() ) {
            s += "+";
        }
        s += p->EntityName() ? p->EntityName() : "?";
    }
    return s;
}

/// <summary>Vrai si l'instance (simple ou complexe) est du type EXPRESS
/// donné ou d'un de ses sous-types, d'après le dictionnaire du schéma.</summary>
bool isA( SDAI_Application_instance * inst, const char * entityName ) {
    if( !inst ) {
        return false;
    }
    const EntityDescriptor * ed = g_registry->FindEntity( entityName );
    if( !ed ) {
        std::cerr << "Entité inconnue du schéma : " << entityName << "\n";
        return false;
    }
    for( SDAI_Application_instance * p : parts( inst ) ) {
        const EntityDescriptor * own = p->eDesc;   // champ public du dictionnaire
        if( own && own->IsA( ed ) ) {
            return true;
        }
    }
    return false;
}

/// <summary>Attribut par nom (insensible à la casse), cherché dans toutes
/// les parties d'une instance complexe. nullptr si absent.</summary>
STEPattribute * attr( SDAI_Application_instance * inst, const char * name ) {
    for( SDAI_Application_instance * p : parts( inst ) ) {
        p->ResetAttributes();
        STEPattribute * a;
        while( ( a = p->NextAttribute() ) ) {
            if( !sameName( a->Name(), name ) ) {
                continue;
            }
            // Attribut redéclaré par un sous-type (ex. items de SHAPE_DIMENSION_REPRESENTATION) :
            // stepcode le marque « dérivé » et porte la valeur dans l'attribut redéfinissant.
            if( a->RedefiningAttr() ) {
                return a->RedefiningAttr();
            }
            if( !a->IsDerived() ) {
                return a;
            }
        }
    }
    return nullptr;
}

/// <summary>Forme texte Part 21 d'un attribut (« #12 », « LENGTH_MEASURE(0.3) »,
/// « (#1,#2) », « 'texte' »…), chaîne vide si absent ou nul.</summary>
std::string text( SDAI_Application_instance * inst, const char * name ) {
    STEPattribute * a = attr( inst, name );
    if( !a || a->is_null() ) {
        return std::string();
    }
    std::string s = a->asStr();
    // Particularité constatée : la forme texte d'un SELECT se termine par un '\0' parasite.
    while( !s.empty() && s.back() == '\0' ) {
        s.pop_back();
    }
    return s;
}

/// <summary>Valeur d'énumération normalisée : stepcode rend « METRE » (sans points),
/// on accepte aussi « .METRE. » pour ne pas dépendre de cette particularité.</summary>
std::string enumText( SDAI_Application_instance * inst, const char * name ) {
    std::string s = text( inst, name );
    if( s.size() >= 2 && s.front() == '.' && s.back() == '.' ) {
        s = s.substr( 1, s.size() - 2 );
    }
    for( char & c : s ) {
        c = ( char )toupper( ( unsigned char )c );
    }
    return s;
}

/// <summary>Chaîne STEP sans ses apostrophes.</summary>
std::string unquote( std::string s ) {
    if( s.size() >= 2 && s.front() == '\'' && s.back() == '\'' ) {
        s = s.substr( 1, s.size() - 2 );
    }
    return s;
}

/// <summary>Toutes les références « #n » d'un texte d'attribut, résolues en instances.</summary>
std::vector<SDAI_Application_instance *> refs( const std::string & s ) {
    std::vector<SDAI_Application_instance *> result;
    for( size_t i = 0; i < s.size(); ++i ) {
        if( s[i] == '#' ) {
            int id = std::atoi( s.c_str() + i + 1 );
            MgrNode * node = g_instances->FindFileId( id );
            if( node ) {
                result.push_back( node->GetApplication_instance() );
            }
        }
    }
    return result;
}

/// <summary>Instance référencée par un attribut simple (entité ou SELECT d'entité).</summary>
SDAI_Application_instance * ref( SDAI_Application_instance * inst, const char * name ) {
    std::vector<SDAI_Application_instance *> r = refs( text( inst, name ) );
    return r.empty() ? nullptr : r.front();
}

/// <summary>Premier nombre réel trouvé dans un texte (« LENGTH_MEASURE(-0.005) » → -0.005).</summary>
bool firstNumber( const std::string & s, double & value ) {
    const char * c = s.c_str();
    while( *c ) {
        if( ( *c >= '0' && *c <= '9' ) || ( ( *c == '-' || *c == '+' || *c == '.' ) && c[1] && ( isdigit( c[1] ) || c[1] == '.' ) ) ) {
            char * end = nullptr;
            value = std::strtod( c, &end );
            if( end != c ) {
                return true;
            }
        }
        ++c;
    }
    return false;
}

/// <summary>Unité résolue : facteur vers l'unité de travail du viewer
/// (mm pour les longueurs, degré pour les angles) et libellé lisible.</summary>
struct Unit {
    double factor = 1.0;
    std::string label = "?";
    bool known = false;
};

/// <summary>Multiplicateur d'un préfixe SI EXPRESS (.MILLI., .CENTI.…).</summary>
double siPrefix( const std::string & p ) {
    static const std::map<std::string, double> prefixes = {
        { "EXA", 1e18 }, { "PETA", 1e15 }, { "TERA", 1e12 }, { "GIGA", 1e9 },
        { "MEGA", 1e6 }, { "KILO", 1e3 }, { "HECTO", 1e2 }, { "DECA", 1e1 },
        { "DECI", 1e-1 }, { "CENTI", 1e-2 }, { "MILLI", 1e-3 }, { "MICRO", 1e-6 },
        { "NANO", 1e-9 }, { "PICO", 1e-12 }, { "FEMTO", 1e-15 }, { "ATTO", 1e-18 }
    };
    auto it = prefixes.find( p );
    return it == prefixes.end() ? 1.0 : it->second;
}

Unit resolveUnit( SDAI_Application_instance * u, int depth = 0 );

/// <summary>Valeur d'un MEASURE_WITH_UNIT convertie (mm / degré) ; raw reçoit la valeur brute.</summary>
bool measureValue( SDAI_Application_instance * m, double & converted, double & raw, Unit & unit ) {
    if( !m || !isA( m, "Measure_with_unit" ) ) {
        return false;
    }
    if( !firstNumber( text( m, "value_component" ), raw ) ) {
        return false;
    }
    unit = resolveUnit( ref( m, "unit_component" ) );
    if( !unit.known && getenv( "PMI_DEBUG" ) ) {
        SDAI_Application_instance * u = ref( m, "unit_component" );
        std::cerr << "[debug] #" << m->StepFileId() << " unit_component='" << text( m, "unit_component" )
                  << "' -> " << ( u ? typeNames( u ) : std::string( "null" ) );
        if( u ) {
            std::cerr << " name='" << text( u, "name" ) << "' factor='" << text( u, "conversion_factor" )
                      << "' prefix='" << text( u, "prefix" ) << "'";
        }
        std::cerr << "\n";
    }
    converted = raw * unit.factor;
    return true;
}

/// <summary>Résout une unité STEP : SI_UNIT (préfixe + nom) ou
/// CONVERSION_BASED_UNIT (facteur × unité de référence, récursif).</summary>
Unit resolveUnit( SDAI_Application_instance * u, int depth ) {
    Unit result;
    if( !u || depth > 5 ) {
        return result;
    }
    if( isA( u, "Conversion_based_unit" ) ) {
        double conv = 0, raw = 0;
        Unit base;
        if( measureValue( ref( u, "conversion_factor" ), conv, raw, base ) && base.known ) {
            result.factor = conv;
            result.label = unquote( text( u, "name" ) );
            result.known = true;
        }
        return result;
    }
    if( isA( u, "Si_unit" ) ) {
        std::string prefix = enumText( u, "prefix" );
        std::string name = enumText( u, "name" );
        double k = siPrefix( prefix );
        if( name == "METRE" ) {
            result.factor = k * 1000.0;           // vers mm
            result.label = ( prefix == "MILLI" ) ? "mm" : prefix + "m";
            result.known = true;
        } else if( name == "RADIAN" ) {
            result.factor = k * 180.0 / 3.14159265358979323846; // vers degré
            result.label = "rad";
            result.known = true;
        } else {
            result.label = name;
        }
    }
    return result;
}

/// <summary>Tolérances géométriques : magnitude (MEASURE_WITH_UNIT, souvent
/// complexe avec MEASURE_REPRESENTATION_ITEM) convertie en mm.</summary>
void dumpTolerances( const std::vector<SDAI_Application_instance *> & all ) {
    for( SDAI_Application_instance * inst : all ) {
        if( !isA( inst, "Geometric_tolerance" ) ) {
            continue;
        }
        double mm = 0, raw = 0;
        Unit unit;
        SDAI_Application_instance * mag = ref( inst, "magnitude" );
        bool ok = measureValue( mag, mm, raw, unit );
        std::cout << "TOL;#" << inst->StepFileId() << ";" << typeNames( inst ) << ";"
                  << unquote( text( inst, "name" ) ) << ";";
        if( ok ) {
            std::cout << raw << ";" << unit.label << ";" << mm;
        } else {
            std::cout << ";;";
            std::cerr << "Tolérance #" << inst->StepFileId() << " sans magnitude lisible\n";
        }
        std::cout << "\n";
    }
}

/// <summary>Cotes : DIMENSIONAL_CHARACTERISTIC_REPRESENTATION → représentation
/// (valeur nominale) + PLUS_MINUS_TOLERANCE → TOLERANCE_VALUE (écarts).</summary>
void dumpDimensions( const std::vector<SDAI_Application_instance *> & all ) {
    // Écarts par cote (#id de DIMENSIONAL_LOCATION/SIZE → inférieur, supérieur).
    struct Bounds { double lower = NAN, upper = NAN; };
    std::map<int, Bounds> bounds;
    for( SDAI_Application_instance * inst : all ) {
        if( !isA( inst, "Plus_minus_tolerance" ) ) {
            continue;
        }
        SDAI_Application_instance * dim = ref( inst, "toleranced_dimension" );
        SDAI_Application_instance * range = ref( inst, "range" );
        if( !dim || !range || !isA( range, "Tolerance_value" ) ) {
            continue;   // LIMITS_AND_FITS (H7…) : hors périmètre de l'essai
        }
        double v = 0, raw = 0;
        Unit unit;
        Bounds & b = bounds[dim->StepFileId()];
        if( measureValue( ref( range, "lower_bound" ), v, raw, unit ) ) b.lower = v;
        if( measureValue( ref( range, "upper_bound" ), v, raw, unit ) ) b.upper = v;
    }

    for( SDAI_Application_instance * inst : all ) {
        if( !isA( inst, "Dimensional_characteristic_representation" ) ) {
            continue;
        }
        SDAI_Application_instance * dim = ref( inst, "dimension" );
        SDAI_Application_instance * rep = ref( inst, "representation" );
        if( !dim || !rep ) {
            continue;
        }
        double nominal = NAN;
        std::string unitLabel;
        if( getenv( "PMI_DEBUG" ) ) {
            std::cerr << "[debug] rep #" << rep->StepFileId() << " " << typeNames( rep ) << " items='"
                      << text( rep, "items" ) << "'\n";
            rep->ResetAttributes();
            for( STEPattribute * a; ( a = rep->NextAttribute() ); ) {
                std::cerr << "   attr " << a->Name() << " derived=" << a->IsDerived()
                          << " redef=" << ( a->RedefiningAttr() != nullptr ) << " = '" << a->asStr() << "'\n";
            }
        }
        for( SDAI_Application_instance * item : refs( text( rep, "items" ) ) ) {
            double v = 0, raw = 0;
            Unit unit;
            if( !measureValue( item, v, raw, unit ) ) {
                continue;
            }
            std::string itemName = unquote( text( item, "name" ) );
            // La valeur nominale est le seul item, ou celui nommé « nominal value ».
            if( std::isnan( nominal ) || sameName( itemName.c_str(), "nominal value" ) ) {
                nominal = v;
                unitLabel = unit.label;
            }
        }
        Bounds b;
        auto it = bounds.find( dim->StepFileId() );
        if( it != bounds.end() ) {
            b = it->second;
        }
        std::cout << "DIM;#" << dim->StepFileId() << ";" << typeNames( dim ) << ";"
                  << unquote( text( dim, "name" ) ) << ";" << nominal << ";"
                  << b.lower << ";" << b.upper << ";" << unitLabel << "\n";
    }
}

} // namespace

int main( int argc, char * argv[] ) {
    if( argc < 2 ) {
        std::cerr << "Usage : " << argv[0] << " fichier.stp\n";
        return 2;
    }
    Registry registry( SchemaInit );
    InstMgr instances;
    STEPfile file( registry, instances, "", false );   // lecture non stricte
    g_registry = &registry;
    g_instances = &instances;

    auto t0 = std::chrono::steady_clock::now();
    file.ReadExchangeFile( argv[1] );
    auto t1 = std::chrono::steady_clock::now();
    std::cerr << "Lecture : " << instances.InstanceCount() << " instances en "
              << std::chrono::duration_cast<std::chrono::milliseconds>( t1 - t0 ).count()
              << " ms, sévérité " << file.Error().severity() << "\n";
    if( file.Error().severity() <= SEVERITY_INCOMPLETE ) {
        file.Error().PrintContents( std::cerr );
    }

    std::vector<SDAI_Application_instance *> all;
    for( int i = 0; i < instances.InstanceCount(); ++i ) {
        SDAI_Application_instance * inst = instances.GetMgrNode( i )->GetApplication_instance();
        if( inst && !isNilSTEPentity( inst ) ) {
            all.push_back( inst );
        }
    }
    dumpTolerances( all );
    dumpDimensions( all );
    return 0;
}
