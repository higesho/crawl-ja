#include "AppHdr.h"

#include "status.h"

#include "ability.h"
#include "art-enum.h" // bearserk
#include "artefact.h"
#include "branch.h"
#include "colour.h"
#include "database.h"
#include "dungeon.h" // DESCENT_STAIRS_KEY
#include "duration-type.h"
#include "env.h"
#include "evoke.h"
#include "fight.h" // weapon_cleaves
#include "item-prop.h"
#include "japanese.h"
#include "level-state-type.h"
#include "mon-abil.h"
#include "mutation.h"
#include "options.h"
#include "orb.h" // orb_limits_translocation in fill_status_info
#include "player-stats.h"
#include "religion.h"
#include "spl-damage.h" // COUPLING_TIME_KEY
#include "state.h" // crawl_state
#include "stringutil.h"
#include "throw.h"
#include "transform.h"
#include "traps.h"
#include "unicode.h" // chop_string
#include "unwind.h"
#include "xom.h"
#include "zot.h" // bezotting_level

#include "duration-data.h"

static int duration_index[NUM_DURATIONS];

void init_duration_index()
{
    COMPILE_CHECK(ARRAYSZ(duration_data) == NUM_DURATIONS);
    for (int i = 0; i < NUM_DURATIONS; ++i)
        duration_index[i] = -1;

    for (unsigned i = 0; i < ARRAYSZ(duration_data); ++i)
    {
        duration_type dur = duration_data[i].dur;
        ASSERT_RANGE(dur, 0, NUM_DURATIONS);
        // Catch redefinitions.
        ASSERT(duration_index[dur] == -1);
        duration_index[dur] = i;
    }
}

static const duration_def* _lookup_duration(duration_type dur)
{
    ASSERT_RANGE(dur, 0, NUM_DURATIONS);
    if (duration_index[dur] == -1)
        return nullptr;
    else
        return &duration_data[duration_index[dur]];
}

const char *duration_name(duration_type dur)
{
    return _lookup_duration(dur)->name();
}

duration_type duration_by_name(const string &name)
{
    string match_str = lowercase_string(name);
    for (int i = 0; i < NUM_DURATIONS; i++)
    {
        const duration_def& def = duration_data[i];

        string light_text = def.light_text;
        string short_text = def.short_text;
        string name_text  = def.name_text;

        lowercase(light_text);
        lowercase(short_text);
        lowercase(name_text);

        if (match_str == short_text
            || match_str == name_text
            || match_str == light_text
            || light_text.find(match_str) != string::npos
            || short_text.find(match_str) != string::npos
            || name_text.find(match_str) != string::npos)
        {
            return def.dur;
        }
    }
    return NUM_DURATIONS;
}

/**
 * Vector of all durations with flag
 *
 */
vector<duration_type> all_duration_with_flag(uint64_t flag)
{
    vector<duration_type> durations_with_flag = {};
    for (int i = 0; i < NUM_DURATIONS; i++)
    {
        duration_type type = (duration_type) duration_index[i];
        const duration_def* def = _lookup_duration(type);
        if (def && def->duration_has_flag(flag)) {
            durations_with_flag.push_back(type);
        }
    }
    return durations_with_flag;
}

bool duration_dispellable(duration_type dur)
{
    return _lookup_duration(dur)->duration_has_flag(D_DISPELLABLE);
}

bool duration_negative(duration_type dur)
{
    return _lookup_duration(dur)->duration_has_flag(D_NEGATIVE);
}

bool duration_extended_by_attacks(duration_type dur)
{
    return _lookup_duration(dur)->duration_has_flag(D_ATTACK_EXTENDED);
}

// 日本語の並べ方(「AとB」「A、BとC」)。fill_status_info_en() のときは英語
static string _list_and()
{
    return jtrans_enabled() ? "と" : " and ";
}

static string _list_comma()
{
    return jtrans_enabled() ? "、" : ", ";
}

static int _bad_ench_colour(int lvl, int orange, int red)
{
    if (lvl >= red)
        return RED;
    else if (lvl >= orange)
        return LIGHTRED;

    return YELLOW;
}

static int _dur_colour(int exp_colour, bool expiring)
{
    if (expiring)
        return exp_colour;
    else
    {
        switch (exp_colour)
        {
        case GREEN:
            return LIGHTGREEN;
        case BLUE:
            return LIGHTBLUE;
        case MAGENTA:
            return LIGHTMAGENTA;
        case LIGHTGREY:
            return WHITE;
        default:
            return exp_colour;
        }
    }
}

static void _mark_expiring(status_info& inf, bool expiring)
{
    if (expiring)
    {
        // 日本語の接尾辞・接頭辞(spl-goditem.cc は jtrans_notrim(" (expiring)")
        // を取り除いている)
        if (!inf.short_text.empty())
            inf.short_text += jtrans_notrim(" (expiring)");
        if (!inf.long_text.empty())
            inf.long_text = jtrans_notrim("Expiring: ") + inf.long_text;
    }
}

/**
 * Populate a status_info struct from the duration_data struct corresponding
 * to the given duration_type.
 *
 * @param[in] dur    The duration in question.
 * @param[out] inf   The status_info struct to be filled.
 * @return           Whether a duration_data struct was found.
 */
static bool _fill_inf_from_ddef(duration_type dur, status_info& inf)
{
    const duration_def* ddef = _lookup_duration(dur);
    if (!ddef)
        return false;

    inf.light_colour = ddef->light_colour;
    // 訳は data-durations.txt(light_text と short_text は [dur] 付き)
    inf.light_text   = tagged_jtrans("[dur]", ddef->light_text);
    inf.short_text   = tagged_jtrans("[dur]", ddef->short_text);
    inf.long_text    = jtrans(ddef->long_text);
    if (ddef->duration_has_flag(D_EXPIRES))
    {
        inf.light_colour = _dur_colour(inf.light_colour, dur_expiring(dur));
        _mark_expiring(inf, dur_expiring(dur));
    }

    return true;
}

static void _describe_airborne(status_info& inf);
static void _describe_glow(status_info& inf);
static void _describe_regen(status_info& inf);
static void _describe_speed(status_info& inf);
static void _describe_poison(status_info& inf);
static void _describe_transform(status_info& inf);
static void _describe_terrain(status_info& inf);
static void _describe_invisible(status_info& inf);
static void _describe_zot(status_info& inf);
static void _describe_gem(status_info& inf);
static void _describe_rev(status_info& inf);
static void _describe_channelled_spell(status_info& inf);
static void _describe_xom_blessing(status_info& inf);

bool fill_status_info(int status, status_info& inf)
{
    inf = status_info();

    bool found = false;

    // Sort out inactive durations, and fill in data from duration_data
    // for the simple durations.
    if (status >= 0 && status < NUM_DURATIONS)
    {
        duration_type dur = static_cast<duration_type>(status);

        if (!you.duration[dur])
            return false;

        found = _fill_inf_from_ddef(dur, inf);
    }

    // Now treat special status types and durations, possibly
    // completing or overriding the defaults set above.
    switch (status)
    {
    case STATUS_STAT_ZERO:
    {
        if (!you.attribute[ATTR_STAT_ZERO])
            break;

        vector<string> stat_str;
        for (int i = STAT_STR; i <= STAT_DEX; ++i)
        {
            stat_type stat = static_cast<stat_type>(i);
            if (you.stat(stat, false) <= 0)
                stat_str.emplace_back(jtrans(stat_desc(stat, SD_NAME)));
        }

        string msg = comma_separated_line(stat_str.begin(), stat_str.end(),
                                          _list_and(), _list_comma());

        inf.light_text   = tagged_jtrans("[dur]", "Crippled");
        inf.light_colour = LIGHTRED;
        inf.short_text   = make_stringf(tagged_jtransc("[dur]", "lost %s"), msg.c_str());
        inf.long_text    = make_stringf(jtransc("You have no %s!"), msg.c_str());
    }
    break;

    case STATUS_DRACONIAN_BREATH:
    {
        if ((!species::is_draconian(you.species)
             || you.experience_level < 7
             || form_changes_anatomy())
            && you.form != transformation::dragon)
        {
            break;
        }

        inf.light_text = tagged_jtrans("[dur]", "Breath");

        const int num = draconian_breath_uses_available();
        if (num == 0)
            inf.light_colour = DARKGREY;
        else
        {
            inf.light_colour = LIGHTCYAN;
            if (num == 2)
                inf.light_text += "+";
            else if (num == 3)
                inf.light_text += "++";
        }
        break;
    }

    case STATUS_BLACK_TORCH:
        if (!you_worship(GOD_YREDELEMNUL))
            break;

        if (!yred_torch_is_raised())
        {
            if (yred_cannot_light_torch_reason().empty())
            {
                inf.light_colour = DARKGRAY;
                inf.light_text = tagged_jtrans("[dur]", "Torch");
            }
        }
        else
        {
            inf.light_colour = MAGENTA;

            if (player_has_ability(ABIL_YRED_HURL_TORCHLIGHT))
            {
                inf.light_text = make_stringf(tagged_jtransc("[dur]", "Torch (%d)"),
                                    yred_get_torch_power());
            }
            else
                inf.light_text = tagged_jtrans("[dur]", "Torch");

            inf.short_text = tagged_jtrans("[dur]", "lit torch");
        }
    break;

    case DUR_DIVINE_SHIELD:
    {
        inf.light_text = make_stringf(tagged_jtransc("[dur]", "Shield (%d)"),
                                        you.duration[DUR_DIVINE_SHIELD]);
    }
    break;

    case STATUS_CORROSION:
        // No blank or double lights
        if (you.corrosion_amount() == 0 || you.duration[DUR_CORROSION])
            break;
        _fill_inf_from_ddef(DUR_CORROSION, inf);
        // Intentional fallthrough
    case DUR_CORROSION:
        inf.light_text = make_stringf(tagged_jtransc("[dur]", "Corr (%d)"),
                          (-1 * you.corrosion_amount()));
        inf.short_text = make_stringf(tagged_jtransc("[dur]", "corroded (%d)"), (-1 * you.corrosion_amount()));
        break;

    case DUR_FLAYED:
        inf.light_text = make_stringf(tagged_jtransc("[dur]", "Flay (%d)"),
                          (-1 * you.props[FLAY_DAMAGE_KEY].get_int()));
        break;

    case DUR_BERSERK:
        if (you.unrand_equipped(UNRAND_BEAR_SPIRIT))
            inf.light_text = tagged_jtrans("[dur]", "Bearserk");
        break;

    case STATUS_NO_POTIONS:
        if (you.duration[DUR_NO_POTIONS] || player_in_branch(BRANCH_COCYTUS)
            || (you.has_mutation(MUT_RENOUNCE_POTIONS)
                && you.props.exists(RENOUNCE_POTIONS_TIMER_KEY)))
        {
            inf.light_colour = !you.can_drink(false) ? DARKGREY : RED;
            inf.light_text   = tagged_jtrans("[dur]", "-Potion");
            inf.short_text   = tagged_jtrans("[dur]", "unable to drink");
            inf.long_text    = jtrans("You cannot drink potions.");
        }
        break;

    case STATUS_ZOT:
        _describe_zot(inf);
        break;

    case STATUS_GEM:
        _describe_gem(inf);
        break;

    case STATUS_REV:
        _describe_rev(inf);
        break;

    case STATUS_AIRBORNE:
        _describe_airborne(inf);
        break;

    case STATUS_BEHELD:
        if (you.beheld())
        {
            inf.light_colour = RED;
            inf.light_text   = tagged_jtrans("[dur]", "Mesm");
            inf.short_text   = tagged_jtrans("[dur]", "mesmerised");
            inf.long_text    = jtrans("You are mesmerised.");
        }
        break;

    case STATUS_PEEKING:
        if (crawl_state.game_is_descent() && !env.properties.exists(DESCENT_STAIRS_KEY)
            && you.elapsed_time > 0)
        {
            inf.light_colour = WHITE;
            inf.light_text   = tagged_jtrans("[dur]", "Peek");
            inf.short_text   = tagged_jtrans("[dur]", "peeking");
            inf.long_text    = jtrans("You are peeking down the stairs.");
        }
        break;

    case STATUS_CONTAMINATION:
        _describe_glow(inf);
        break;

    case STATUS_BACKLIT:
        if (you.backlit())
        {
            inf.short_text = tagged_jtrans("[dur]", "glowing");
            inf.long_text  = jtrans("You are glowing.");
        }
        break;

    case STATUS_UMBRA:
        if (you.umbra())
        {
            inf.short_text   = tagged_jtrans("[dur]", "wreathed by umbra");
            inf.long_text    = jtrans("You are wreathed by an umbra.");
        }
        break;

    case STATUS_NET:
        if (you.attribute[ATTR_HELD])
        {
            inf.light_colour = RED;
            inf.light_text   = tagged_jtrans("[dur]", "Held");
            inf.short_text   = tagged_jtrans("[dur]", "held");
            inf.long_text    = make_stringf(jtransc("You are %s."),
                                            jtransc(held_status()));
        }
        break;

    case STATUS_REGENERATION:
        // DUR_TROGS_HAND and inhibited regeneration
        _describe_regen(inf);
        break;

    case STATUS_SPEED:
        _describe_speed(inf);
        break;

    case STATUS_LIQUEFIED:
    {
        if (you.liquefied_ground() || you.duration[DUR_LIQUEFYING])
        {
            inf.light_colour = BROWN;
            inf.light_text   = tagged_jtrans("[dur]", "SlowM");
            inf.short_text   = tagged_jtrans("[dur]", "slowed movement");
            inf.long_text    = jtrans("Your movement is slowed on this liquid ground.");
        }
        break;
    }

    case STATUS_AUGMENTED:
    {
        int level = augmentation_amount();

        if (level > 0)
        {
            inf.light_colour = (level == 3) ? WHITE :
                               (level == 2) ? LIGHTBLUE
                                            : BLUE;

            inf.light_text = tagged_jtrans("[dur]", "Aug");
        }
        break;
    }

    case DUR_CONFUSING_TOUCH:
    {
        inf.long_text = you.hands_act("are", "glowing red.");
        break;
    }

    case DUR_SLIMIFY:
    {
        inf.long_text = you.hands_act("are", "covered in slime.");
        break;
    }

    case DUR_POISONING:
        _describe_poison(inf);
        break;

    case DUR_POWERED_BY_DEATH:
    {
        const int pbd_str = you.props[POWERED_BY_DEATH_KEY].get_int();
        if (pbd_str > 0)
        {
            inf.light_colour = LIGHTMAGENTA;
            inf.light_text   = make_stringf(tagged_jtransc("[dur]", "Regen (%d)"), pbd_str);
        }
        break;
    }

    case STATUS_INVISIBLE:
        _describe_invisible(inf);
        break;

    case STATUS_MANUAL:
    {
        string skills = manual_skill_names();
        if (!skills.empty())
        {
            // manual_skill_names() は日本語のスキル名を返す
            inf.short_text = make_stringf(tagged_jtransc("[dur]", "studying %s"),
                                          manual_skill_names(true).c_str());
            inf.long_text = make_stringf(jtransc("You are studying %s."),
                                         skills.c_str());
        }
        break;
    }

    case DUR_TRANSFORMATION:
        _describe_transform(inf);
        break;

    case STATUS_CONSTRICTED:
        if (you.is_constricted())
        {
            // Our constrictor isn't, valid so don't report this status.
            if (you.has_invalid_constrictor())
                return false;

            const monster * const cstr = monster_by_mid(you.constricted_by);
            ASSERT(cstr);

            inf.light_colour = YELLOW;
            inf.light_text   = tagged_jtrans("[dur]", "Constr");

            if (you.constricted_type == CONSTRICT_ROOTS)
                inf.short_text   = tagged_jtrans("[dur]", "constricted (roots)");
            else if (you.constricted_type == CONSTRICT_BVC)
                inf.short_text   = tagged_jtrans("[dur]", "constricted (zombie hands)");
            else
                inf.short_text   = tagged_jtrans("[dur]", "constricted");
        }
        break;

    case STATUS_TERRAIN:
        _describe_terrain(inf);
        break;

    // Also handled by DUR_SILENCE, see duration-data.h
    case STATUS_SILENCE:
        if (silenced(you.pos()) && !you.duration[DUR_SILENCE])
        {
            // Only display the status light if not using the noise bar.
            if (Options.equip_bar)
            {
                inf.light_colour = LIGHTRED;
                inf.light_text   = tagged_jtrans("[dur]", "Sil");
            }
            inf.short_text   = tagged_jtrans("[dur]", "silenced");
            inf.long_text    = jtrans("You are silenced.");
        }
        if (Options.equip_bar && you.duration[DUR_SILENCE])
        {
            inf.light_colour = LIGHTMAGENTA;
            inf.light_text = tagged_jtrans("[dur]", "Sil");
        }
        break;

    case STATUS_SERPENTS_LASH:
        if (you.attribute[ATTR_SERPENTS_LASH] > 0)
        {
            inf.light_colour = WHITE;
            inf.light_text
               = make_stringf(tagged_jtransc("[dur]", "Lash (%u)"),
                              you.attribute[ATTR_SERPENTS_LASH]);
            inf.short_text = tagged_jtrans("[dur]", "serpent's lash");
            inf.long_text = jtrans("You are moving at supernatural speed.");
        }
        break;

    case STATUS_HEAVENLY_STORM:
        if (you.props.exists(WU_JIAN_HEAVENLY_STORM_KEY))
        {
            inf.light_colour = WHITE;
            inf.light_text
                = make_stringf(tagged_jtransc("[dur]", "Heavenly (%d)"),
                               you.props[WU_JIAN_HEAVENLY_STORM_KEY].get_int());
        }
        break;

    case DUR_FUGUE:
    {
        int fugue_pow = you.props[FUGUE_KEY].get_int();
        // Hey now / you're a damned star / get your fugue on / go slay
        const char* fugue_star = fugue_pow == FUGUE_MAX_STACKS ? "*" : "";
        inf.light_text = make_stringf(tagged_jtransc("[dur]", "Fugue (%s%u%s)"),
                                      fugue_star, fugue_pow, fugue_star);
    }
    break;

    case DUR_WEREFURY:
        inf.light_text = make_stringf(tagged_jtransc("[dur]", "Slay +%d"), you.props[WEREFURY_KEY].get_int());
    break;

    case DUR_DEVIOUS:
    {
        const int stacks = you.props[DEVIOUS_KEY].get_int();
        if (stacks == 1)
            inf.light_colour = BLUE;
        else if (stacks == 2)
            inf.light_colour = LIGHTBLUE;
        else
            inf.light_colour = WHITE;
    }
    break;

    case STATUS_CLAUSTROPHOBIA:
        if (you.has_bane(BANE_CLAUSTROPHOBIA))
        {
            const int stacks = you.props[CLAUSTROPHOBIA_KEY].get_int();
            if (stacks > 0)
            {
                inf.light_colour = LIGHTRED;
                inf.light_text = make_stringf(tagged_jtransc("[dur]", "Phobia (-%d)"), stacks);
            }
        }
    break;

    case DUR_STICKY_FLAME:
    {
        int intensity = you.props[STICKY_FLAME_POWER_KEY].get_int();

        // These thresholds are fairly arbitrary and likely could use adjusting.
        if (intensity >= 13)
        {
            inf.light_colour = LIGHTRED;
            inf.light_text = tagged_jtrans("[dur]", "Fire++");
        }
        else if (intensity > 7)
            inf.light_text = tagged_jtrans("[dur]", "Fire+");
        else
            inf.light_text = tagged_jtrans("[dur]", "Fire");
        break;
    }

    case STATUS_BEOGH:
        if (env.level_state & LSTATE_BEOGH && can_convert_to_beogh())
        {
            inf.light_colour = WHITE;
            inf.light_text = tagged_jtrans("[dur]", "Beogh");
        }
        break;

    case DUR_FLOODED:
        inf.light_text  = tagged_jtrans("[dur]", "Flooded");
        inf.short_text  = tagged_jtrans("[dur]", "flooded lungs");
        inf.long_text   = make_stringf(jtransc("Your lungs are flooded with %s and you "
                                               "cannot breathe."),
                                       tagged_jtrans("[substance]",
                                           you.props[WATER_HOLD_SUBSTANCE_KEY].get_string()).c_str());
        break;

    case STATUS_DRAINED:
    {
        const int drain_perc = 100 * -you.hp_max_adj_temp / get_real_hp(false, false);

        if (drain_perc >= 50)
        {
            inf.light_colour = MAGENTA;
            inf.light_text   = tagged_jtrans("[dur]", "Drain");
            inf.short_text   = tagged_jtrans("[dur]", "extremely drained");
            inf.long_text    = jtrans("Your life force is extremely drained.");
        }
        else if (drain_perc >= 30)
        {
            inf.light_colour = RED;
            inf.light_text   = tagged_jtrans("[dur]", "Drain");
            inf.short_text   = tagged_jtrans("[dur]", "very heavily drained");
            inf.long_text    = jtrans("Your life force is very heavily drained.");
        }
        else if (drain_perc >= 20)
        {
            inf.light_colour = LIGHTRED;
            inf.light_text   = tagged_jtrans("[dur]", "Drain");
            inf.short_text   = tagged_jtrans("[dur]", "heavily drained");
            inf.long_text    = jtrans("Your life force is heavily drained.");
        }
        else if (drain_perc >= 10)
        {
            inf.light_colour = YELLOW;
            inf.light_text   = tagged_jtrans("[dur]", "Drain");
            inf.short_text   = tagged_jtrans("[dur]", "drained");
            inf.long_text    = jtrans("Your life force is drained.");
        }
        else if (you.hp_max_adj_temp)
        {
            inf.light_colour = LIGHTGREY;
            inf.light_text   = tagged_jtrans("[dur]", "Drain");
            inf.short_text   = tagged_jtrans("[dur]", "lightly drained");
            inf.long_text    = jtrans("Your life force is lightly drained.");
        }
        break;

    }
    case STATUS_CHANNELLING_SPELL:
        _describe_channelled_spell(inf);
        break;

    case STATUS_DIG:
        if (you.digging)
        {
            inf.light_colour = WHITE;
            inf.light_text   = tagged_jtrans("[dur]", "Dig");
        }
        break;

    case STATUS_BRIBE:
    {
        int bribe = 0;
        vector<string> places;
        for (int i = 0; i < NUM_BRANCHES; i++)
        {
            branch_type br = gozag_fixup_branch(static_cast<branch_type>(i));

            if (branch_bribe[br] > 0)
            {
                if (player_in_branch(static_cast<branch_type>(i)))
                    bribe = branch_bribe[br];

                places.push_back(branch_name_j(branches[static_cast<branch_type>(i)]
                                               .longname));
            }
        }

        if (bribe > 0)
        {
            inf.light_colour = (bribe >= 2000) ? WHITE :
                                (bribe >= 1000) ? LIGHTBLUE
                                                : BLUE;

            inf.light_text = tagged_jtrans("[dur]", "Bribe");
            inf.short_text = make_stringf(tagged_jtransc("[dur]", "bribing [%s]"),
                                           comma_separated_line(places.begin(),
                                                                places.end(),
                                                                _list_comma(),
                                                                _list_comma())
                                                                .c_str());
            inf.long_text = make_stringf(jtransc("You are bribing %s."),
                                         comma_separated_line(places.begin(),
                                                              places.end(),
                                                              _list_and(),
                                                              _list_comma())
                                                              .c_str());
        }
        break;
    }

    case DUR_HORROR:
    {
        const int horror = you.props[HORROR_PENALTY_KEY].get_int();
        inf.light_text = make_stringf(tagged_jtransc("[dur]", "Horr (%d)"), -1 * horror);
        if (horror >= HORROR_LVL_OVERWHELMING)
        {
            inf.light_colour = RED;
            inf.short_text   = tagged_jtrans("[dur]", "overwhelmed with horror");
            inf.long_text    = jtrans("Horror overwhelms you!");
        }
        else if (horror >= HORROR_LVL_EXTREME)
        {
            inf.light_colour = LIGHTRED;
            inf.short_text   = tagged_jtrans("[dur]", "extremely horrified");
            inf.long_text    = jtrans("You are extremely horrified!");
        }
        else if (horror)
        {
            inf.light_colour = YELLOW;
            inf.short_text   = tagged_jtrans("[dur]", "horrified");
            inf.long_text    = jtrans("You are horrified!");
        }
        break;
    }

    case STATUS_CLOUD:
    {
        cloud_type cloud = cloud_type_at(you.pos());
        if (Options.cloud_status && cloud != CLOUD_NONE)
        {
            inf.light_text = tagged_jtrans("[dur]", "Cloud");
            // TODO: make the colour based on the cloud's color; requires elemental
            // status lights, though.
            const bool yours = cloud_is_yours_at(you.pos());
            const bool danger = cloud_damages_over_time(cloud, true, yours);
            inf.light_colour = danger ? LIGHTRED : DARKGREY;
        }
        break;
    }

    case STATUS_ORB:
    {
        if (player_has_orb())
        {
            inf.light_colour = LIGHTMAGENTA;
            inf.light_text = tagged_jtrans("[dur]", "Orb");
        }
        else if (you.unrand_equipped(UNRAND_CHARLATANS_ORB))
        {
            inf.light_colour = LIGHTMAGENTA;
            inf.light_text = tagged_jtrans("[dur]", "Orb?");
        }
        else if (orb_limits_translocation())
        {
            inf.light_colour = MAGENTA;
            inf.light_text = tagged_jtrans("[dur]", "Orb");
        }

        break;
    }

    case STATUS_STILL_WINDS:
        if (env.level_state & LSTATE_STILL_WINDS)
        {
            inf.light_colour = BROWN;
            inf.light_text = tagged_jtrans("[dur]", "-Clouds");
        }
        break;

    case STATUS_DUEL:
        if (okawaru_duel_active())
        {
            inf.light_colour = WHITE;
            inf.light_text   = tagged_jtrans("[dur]", "Duel");
            inf.short_text   = tagged_jtrans("[dur]", "duelling");
            inf.long_text    = jtrans("You are engaged in single combat.");
        }
        break;

    case STATUS_CANINE_FAMILIAR_ACTIVE:
        if (canine_familiar_is_alive())
        {
            inf.light_colour = WHITE;
            inf.light_text   = tagged_jtrans("[dur]", "Dog");
            inf.short_text   = tagged_jtrans("[dur]", "inugami summoned");
            inf.long_text    = jtrans("Your inugami has been summoned.");
        }
        break;

    case STATUS_NO_SCROLL:
        if (you.duration[DUR_NO_SCROLLS] || player_in_branch(BRANCH_GEHENNA)
            || (you.has_mutation(MUT_RENOUNCE_SCROLLS)
                && you.props.exists(RENOUNCE_SCROLLS_TIMER_KEY)))
        {
            inf.light_colour = RED;
            inf.light_text   = tagged_jtrans("[dur]", "-Scroll");
            inf.short_text   = tagged_jtrans("[dur]", "unable to read");
            inf.long_text    = jtrans("You cannot read scrolls.");
        }
        break;

    case STATUS_RF_ZERO:
        if (!you.penance[GOD_IGNIS]
            || player_res_fire(false, true, true) < 0)
        {
            // XXX: would it be better to only show this
            // if you would otherwise have rF+ & to warn
            // on using a potion of resistance..?
            break;
        }
        inf.light_colour = RED;
        inf.light_text   = tagged_jtrans("[dur]", "rF0");
        inf.short_text   = tagged_jtrans("[dur]", "fire susceptible");
        inf.long_text    = jtrans("You cannot resist fire.");
        break;

    case STATUS_LOWERED_WL:
        // Don't double the light if under a duration
        if (!player_in_branch(BRANCH_TARTARUS) || you.duration[DUR_LOWERED_WL])
            break;
        if (player_in_branch(BRANCH_TARTARUS))
            _fill_inf_from_ddef(DUR_LOWERED_WL, inf);
        break;

    case DUR_FUSILLADE:
        if (!enough_mp(2, true))
            inf.light_colour = DARKGREY;
        break;

    case STATUS_GRAVE_CLAW_UNAVAILABLE:
        if (you.has_spell(SPELL_GRAVE_CLAW)
            && you.props[GRAVE_CLAW_CHARGES_KEY].get_int() == 0)
        {
            inf.light_colour = DARKGREY;
            inf.light_text = tagged_jtrans("[dur]", "-GClaw");
        }
        break;

    case DUR_GROWING_DESTRUCTION:
    {
        inf.light_text = tagged_jtrans("[dur]", "Destr");
        const int stacks = you.props[MAKHLEB_ATROCITY_STACKS_KEY].get_int();
        for (int i = 0; i < stacks - 1; ++i)
            inf.light_text += "+";
        if (stacks == MAKHLEB_ATROCITY_MAX_STACKS)
            inf.light_colour = LIGHTBLUE;
    }
    break;

    case STATUS_CRUCIBLE_DEBT:
    {
        if (player_in_branch(BRANCH_CRUCIBLE))
        {
            inf.light_text = tagged_jtrans("[dur]", "Pact");
            const int debt = you.props[MAKHLEB_CRUCIBLE_DEBT_KEY].get_int();
            if (debt > 20)
                inf.light_colour = MAGENTA;
            else if (debt > 10)
                inf.light_colour = RED;
            else if (debt > 5)
                inf.light_colour = LIGHTRED;
            else if (debt > 0)
                inf.light_colour = YELLOW;
            else
            {
                inf.light_text = tagged_jtrans("[dur]", "Escape!");
                inf.light_colour = WHITE;
            }
        }
        break;
    }

    case DUR_PARAGON_ACTIVE:
    {
        if (paragon_defense_bonus_active())
        {
            inf.light_colour = WHITE;
            inf.light_text = tagged_jtrans("[dur]", "Protected");
        }
        break;
    }

    case DUR_FORTRESS_BLAST_TIMER:
        inf.light_colour = WHITE;
        inf.light_text = tagged_jtrans("[dur]", "Blast") + string(max(0, (40 - you.duration[DUR_FORTRESS_BLAST_TIMER]) / 10), '.');
        inf.short_text = tagged_jtrans("[dur]", "fortress blast");
        inf.long_text = jtrans("Preparing a Fortress Blast.");
        break;

    case DUR_TELEPORT:
        if (you.props.exists(TELEPORTITIS_SOURCE))
        {
            inf.light_text   = tagged_jtrans("[dur]", "!Tele!");
            inf.light_colour = RED;
            inf.short_text   = tagged_jtrans("[dur]", "teleporting to hostiles");
            inf.long_text    = jtrans("You are about to teleport to other enemies.");
        }
        break;

    case STATUS_TRICKSTER:
        if (you.has_mutation(MUT_TRICKSTER))
        {
            const int bonus = trickster_bonus();
            if (bonus > 0)
            {
                double ac = bonus / 100.0;
                inf.short_text = make_stringf(tagged_jtransc("[dur]", "trickster (+%.1f AC)"), ac);
                inf.long_text = make_stringf(jtransc("You are bolstered by spread misfortune (+%.1f AC)"), ac);
            }
        }
        break;

    case DUR_DROWSY:
        if (you.duration[DUR_DROWSY] > 70)
            inf.light_colour = LIGHTRED;
        else if (you.duration[DUR_DROWSY] >= 35)
            inf.light_colour = RED;
        else
            inf.light_colour = LIGHTGREY;
        break;

    case DUR_SLIMIFYING:
        if (you.duration[DUR_SLIMIFYING] > 140)
            inf.light_colour = LIGHTMAGENTA;
        else if (you.duration[DUR_SLIMIFYING] >= 75)
            inf.light_colour = RED;
        else
            inf.light_colour = YELLOW;
        break;

    case STATUS_MNEMOPHAGE:
        if (!you.duration[DUR_ENKINDLED] && you.has_mutation(MUT_MNEMOPHAGE))
        {
            inf.light_colour = CYAN;
            inf.light_text = make_stringf(tagged_jtransc("[dur]", "Memories (%d)"), you.props[ENKINDLE_CHARGES_KEY].get_int());
        }
        break;

    case DUR_ENKINDLED:
        inf.light_text = make_stringf(tagged_jtransc("[dur]", "Enkindled (%d)"), you.props[ENKINDLE_CHARGES_KEY].get_int());
        break;

    case STATUS_SHROUD:
        if (you.has_mutation(MUT_SLIME_SHROUD)
                && !you.duration[DUR_SHROUD_TIMEOUT])
        {
            inf.light_colour = GREEN;
            // DUR_SHROUD_TIMEOUT の "Shroud"(data-durations.txt)と訳し分ける
            inf.light_text   = tagged_jtrans("[status]", "Shroud");
            inf.short_text   = tagged_jtrans("[dur]", "slimy shroud");
        }
        break;

    case STATUS_OSTRACISM:
        if (you.attribute[ATTR_OSTRACISM] > 0)
        {
            inf.light_text = tagged_jtrans("[dur]", "Ostracised");
            if (!god_cares_about_ostracism())
                inf.light_colour = DARKGREY;
            else if (you.attribute[ATTR_OSTRACISM] > 120)
                inf.light_colour = MAGENTA;
            else if (you.attribute[ATTR_OSTRACISM] > 80)
                inf.light_colour = RED;
            else
                inf.light_colour = YELLOW;
        }
        break;

    case STATUS_TESSERACT:
        if (level_id::current() == level_id(BRANCH_ZOT, 5)
            && you.props.exists(TESSERACT_SPAWN_COUNTER_KEY))
        {
            const int count = you.props[TESSERACT_SPAWN_COUNTER_KEY].get_int();
            if (count >= 50)
                inf.light_colour = LIGHTMAGENTA;
            else
                inf.light_colour = RED;

            inf.light_text = tagged_jtrans("[dur]", "Tesseract");
        }
        break;

    case STATUS_SUNDER_READY:
        if (you.sunder_is_ready())
        {
            inf.light_colour = WHITE;
            inf.light_text = tagged_jtrans("[dur]", "Sunder");
        }
        break;

    case DUR_INDOMITABLE:
        inf.light_text = make_stringf(tagged_jtransc("[dur]", "Indom (%d)"), you.duration[DUR_INDOMITABLE] / 100);
        inf.short_text = make_stringf(tagged_jtransc("[dur]", "indomitable (%d)"), you.duration[DUR_INDOMITABLE] / 100);
        break;

    case DUR_SALVO:
        inf.light_text = make_stringf(tagged_jtransc("[dur]", "Salvo (%d)"), you.props[SALVO_KEY].get_int());
        inf.short_text = make_stringf(tagged_jtransc("[dur]", "salvo (%d)"), you.props[SALVO_KEY].get_int());
        break;

    case STATUS_JADEMANTLE_CRYSTALS:
    {
        if (you.form == transformation::jademantle && you.props.exists(JADEMANTLE_CRYSTAL_KEY))
        {
            inf.light_text = tagged_jtrans("[dur]", "Crystals");
            inf.light_colour = LIGHTGREEN;

            const int crystals = you.props[JADEMANTLE_CRYSTAL_KEY].get_int();
            inf.light_text_formatted =
                make_stringf(tagged_jtransc("[dur]", "<%s>Cr<%s>ys<%s>ta<%s>ls"),
                            (crystals & (int)spschool::earth) ? "yellow"    : "darkgrey",
                            (crystals & (int)spschool::fire)  ? "lightred"  : "darkgrey",
                            (crystals & (int)spschool::air)   ? "lightcyan" : "darkgrey",
                            (crystals & (int)spschool::ice)   ? "lightblue" : "darkgrey");
        }
    }
    break;

    case STATUS_HYPNOTAIL:
        if (you.form == transformation::hypnogecko)
        {
            if (you.props.exists(HYPNOGECKO_LOST_TAIL_KEY))
            {
                inf.light_text = tagged_jtrans("[dur]", "-Tail");
                inf.light_colour = YELLOW;
            }
        }
        break;

    case DUR_VAPOURISE:
    {
        cloud_struct dummy;
        dummy.type = mistmane_cloud_type(static_cast<potion_type>(you.props[MISTMANE_VAPOUR_KEY].get_int()));
        inf.light_text = tagged_jtrans("[dur]", "Vapour");
        inf.light_colour = element_colour(get_cloud_colour(dummy), you.pos(), true);
        inf.short_text = make_stringf(tagged_jtransc("[dur]", "vapourise (%s)"),
                                      tagged_jtransc("[cloud]", cloud_type_name(dummy.type, true)));
        inf.long_text = make_stringf(jtransc("producing %s"),
                                     tagged_jtransc("[cloud]", cloud_type_name(dummy.type)));
    }
    break;

    case STATUS_FLOOR_LOCK:
    {
        if (you.attribute[ATTR_XOM_FLOOR_LOCK] > 0)
        {
            inf.light_text = make_stringf(tagged_jtransc("[dur]", "Lock (%d)"), you.attribute[ATTR_XOM_FLOOR_LOCK]);
            inf.light_colour = LIGHTMAGENTA;
        }
    }
    break;

    case STATUS_XOM_BLESSING:
        _describe_xom_blessing(inf);
        break;

    case STATUS_DISGUISE_COOLDOWN:
        if (you.attribute[ATTR_XOM_BLESSING] == XOM_BLESSING_SNEAKY
            && you.props.exists(XOM_DISGUISE_RECOVERY_KEY))
        {
            inf.light_text = tagged_jtrans("[dur]", "-Disguise");
            inf.light_colour = YELLOW;
            inf.short_text = tagged_jtrans("[dur]", "on disguise cooldown");
        }
        break;

    default:
        if (!found)
        {
            inf.light_colour = RED;
            inf.light_text   = tagged_jtrans("[dur]", "Missing");
            inf.short_text   = tagged_jtrans("[dur]", "missing status");
            inf.long_text    = jtrans("Missing status description.");
            return false;
        }
        else
            break;
    }
    return true;
}

string status_light_description(const status_info& inf)
{
    // Split off any extra info, e.g. counts for things like Zot and Flay.
    // (Status db descriptions never have spaces. Except Trog's Hand.)
    string dbname = split_string(" ", inf.light_text, true, true, 1)[0];
    // unsplit Trog's Hand so it uses the correct entry
    if (inf.light_text == "Regen Will++")
        dbname = inf.light_text;
    // Don't claim Zot is impending when it's not near.
    if (dbname == "Zot" && inf.light_colour == WHITE)
        dbname = "Zot count";
    string dbdesc = getLongDescription(dbname + " status");
    trim_string_right(dbdesc);

    if (dbdesc.empty())
        dbdesc = jtrans("No description found");

    // 日本語版: 日本語の short_text では「(時間切れ間近)」の形になっている
    if (inf.short_text.find(" (expiring)") != string::npos
        || inf.short_text.find(jtrans_notrim(" (expiring)")) != string::npos)
    {
        dbdesc += jtrans_notrim(" (expiring)");
    }

    return dbdesc;
}

bool fill_status_info_en(int status, status_info& inf)
{
    // jtrans() は language = ja 以外では英文をそのまま返すので、
    // 一時的に英語に切り替えて同じ処理で埋める
    unwind_var<lang_t> en(Options.language, lang_t::EN);
    return fill_status_info(status, inf);
}

static colour_t _gem_light_colour(int d_aut_left)
{
    if (d_aut_left < 100)
        return LIGHTMAGENTA;
    if (d_aut_left < 250)
        return RED;
    if (d_aut_left < 500)
        return YELLOW;
    return WHITE;
}

static void _describe_gem(status_info& inf)
{
    if (!Options.always_show_gems)
        return;

    const gem_type gem = gem_for_branch(you.where_are_you);
    if (gem == NUM_GEM_TYPES)
        return;

    if (!Options.more_gem_info && you.gems_found[gem])
        return;

    const int time_taken = you.gem_time_spent[gem];
    const int limit = gem_time_limit(gem);
    if (time_taken >= limit)
        return; // already lost...

    if (!gem_clock_active() && !you.gems_found[gem])
    {
        // player has picked up the orb, but the gem has not yet shattered
        inf.light_text = " " + tagged_jtrans("[dur]", "Gem (*)");
        inf.light_colour = CYAN;
        return;
    }
    const int d_aut_left = (limit - time_taken + 9) / 10;
    inf.light_text = make_stringf(tagged_jtransc("[dur]", "Gem (%d)"), d_aut_left);
    inf.light_colour = _gem_light_colour(d_aut_left);
}

static void _describe_zot(status_info& inf)
{
    const int lvl = bezotting_level();
    if (lvl > 0)
    {
        inf.short_text = tagged_jtrans("[dur]", "bezotted");
        inf.long_text = jtrans("Zot is approaching!");
    }
    else if (!Options.always_show_zot && !you.has_mutation(MUT_SHORT_LIFESPAN)
             || !zot_clock_active())
    {
        return;
    }

    // XX code dup with overview screen
    inf.light_text = make_stringf(tagged_jtransc("[dur]", "Zot (%d)"), turns_until_zot());
    switch (lvl)
    {
        case 0:
            inf.light_colour = WHITE;
            break;
        case 1:
            inf.light_colour = YELLOW;
            break;
        case 2:
            inf.light_colour = RED;
            break;
        case 3:
        default:
            inf.light_colour = LIGHTMAGENTA;
            break;
    }
}

static void _describe_glow(status_info& inf)
{
    // Don't show a status light until we have contam that does something.
    if (!player_harmful_contamination())
        return;

    if (you.magic_contamination >= 2000)
        inf.light_colour = RED;
    else
        inf.light_colour = YELLOW;
    inf.light_text = tagged_jtrans("[dur]", "Contam");

    inf.short_text = describe_contamination(false);
    inf.long_text = describe_contamination();
}

static void _describe_rev(status_info& inf)
{
    if (!you.has_mutation(MUT_WARMUP_STRIKES) || !you.rev_percent())
        return;

    const int tier = you.rev_tier();
    switch (tier)
    {
        case 1:
            inf.light_colour = BLUE;
            inf.light_text   = tagged_jtrans("[dur]", "Rev");
            inf.short_text   = tagged_jtrans("[dur]", "revving");
            inf.long_text    = jtrans("You're starting to limber up.");
            return;

        case 2:
            inf.light_colour = LIGHTBLUE;
            inf.light_text   = tagged_jtrans("[dur]", "Rev+");
            inf.short_text   = tagged_jtrans("[dur]", "revving");
            inf.long_text    = jtrans("You're limbering up.");
            return;

        case 3:
            inf.light_colour = WHITE;
            inf.light_text   = tagged_jtrans("[dur]", "Rev*");
            inf.short_text   = tagged_jtrans("[dur]", "revved");
            inf.long_text    = jtrans("You're fully limbered up.");
            return;
    }
}

static void _describe_regen(status_info& inf)
{
    if (you.duration[DUR_TROGS_HAND])
    {
        inf.light_colour = _dur_colour(BLUE, dur_expiring(DUR_TROGS_HAND));
        inf.light_text = tagged_jtrans("[dur]", "Regen Will++");
        inf.short_text = tagged_jtrans("[dur]", "regenerating");
        inf.long_text  = jtrans("You are regenerating.");
        _mark_expiring(inf, dur_expiring(DUR_TROGS_HAND));
    }
    else if (regeneration_is_inhibited())
    {
        inf.light_colour = RED;
        inf.light_text = tagged_jtrans("[dur]", "-Regen");
        inf.short_text = tagged_jtrans("[dur]", "inhibited regen");
        inf.long_text = jtrans("Your regeneration is inhibited by nearby monsters.");
    }
}

static void _describe_poison(status_info& inf)
{
    int pois_perc = (you.hp <= 0) ? 100
                                  : ((you.hp - max(0, poison_survival())) * 100 / you.hp);
    inf.light_colour = (player_res_poison(false) >= 3
                        ? DARKGREY : _bad_ench_colour(pois_perc, 35, 100));
    inf.light_text   = tagged_jtrans("[dur]", "Pois");
    const string poisoned =
         (pois_perc >= 100) ? tagged_jtrans("[dur]", "lethally poisoned") :
         (pois_perc > 65)   ? tagged_jtrans("[dur]", "seriously poisoned") :
         (pois_perc > 35)   ? tagged_jtrans("[dur]", "quite poisoned")
                            : tagged_jtrans("[dur]", "mildly poisoned");
    inf.short_text   = poisoned
        + make_stringf(" (%d -> %d)", you.hp, poison_survival());
    inf.long_text    = make_stringf(jtransc("You are %s."),
                                    inf.short_text.c_str());
}

static void _describe_speed(status_info& inf)
{
    bool slow = you.duration[DUR_SLOW] || have_stat_zero();
    bool fast = you.duration[DUR_HASTE];

    if (slow && fast)
    {
        inf.light_colour = MAGENTA;
        inf.light_text   = tagged_jtrans("[dur]", "Fast+Slow");
        inf.short_text   = tagged_jtrans("[dur]", "hasted and slowed");
        inf.long_text = jtrans("You are under both slowing and hasting effects.");
    }
    else if (slow)
    {
        inf.light_colour = RED;
        inf.light_text   = tagged_jtrans("[dur]", "Slow");
        inf.short_text   = tagged_jtrans("[dur]", "slowed");
        inf.long_text    = jtrans("You are slowed.");
    }
    else if (fast)
    {
        inf.light_colour = _dur_colour(BLUE, dur_expiring(DUR_HASTE));
        inf.light_text   = tagged_jtrans("[dur]", "Fast");
        inf.short_text = tagged_jtrans("[dur]", "hasted");
        inf.long_text = jtrans("Your actions are hasted.");
        _mark_expiring(inf, dur_expiring(DUR_HASTE));
    }
}

static void _describe_airborne(status_info& inf)
{
    if (!you.airborne())
        return;

    const bool perm      = you.permanent_flight();
    const bool expiring  = (!perm && dur_expiring(DUR_FLIGHT));
    const bool emergency = you.props[EMERGENCY_FLIGHT_KEY].get_bool();

    inf.light_colour = perm ? WHITE : emergency ? LIGHTRED : BLUE;
    inf.light_text   = tagged_jtrans("[dur]", "Fly");
    inf.short_text   = tagged_jtrans("[dur]", "flying");
    inf.long_text    = jtrans("You are flying.");
    inf.light_colour = _dur_colour(inf.light_colour, expiring);
    _mark_expiring(inf, expiring);
}

/**
 * Populate a status info struct with a description of the player's current
 * form.
 *
 * @param[out] inf  The status info struct to be populated.
 */
static void _describe_transform(status_info& inf)
{
    if (you.form == transformation::none)
        return;

    const Form * const form = get_form();
    // get_long_name() と get_description() は日本語を返す
    inf.light_text = tagged_jtrans("[form]", form->short_name);
    inf.short_text = form->get_long_name();
    inf.long_text = form->get_description();

    const bool expire  = dur_expiring(DUR_TRANSFORMATION);
    inf.light_colour = _dur_colour(GREEN, expire);
    _mark_expiring(inf, expire);
}

static void _describe_terrain(status_info& inf)
{
    switch (env.grid(you.pos()))
    {
    case DNGN_SHALLOW_WATER:
        inf.light_colour = LIGHTBLUE;
        inf.light_text = tagged_jtrans("[dur]", "Water");
        break;
    case DNGN_DEEP_WATER:
        inf.light_colour = BLUE;
        inf.light_text = tagged_jtrans("[dur]", "Water");
        break;
    case DNGN_LAVA:
        inf.light_colour = RED;
        inf.light_text = tagged_jtrans("[dur]", "Lava");
        break;
    default:
        ;
    }
}

static void _describe_invisible(status_info& inf)
{
    if (!you.duration[DUR_INVIS])
        return;

    inf.light_colour = _dur_colour(BLUE, dur_expiring(DUR_INVIS));
    inf.light_text   = tagged_jtrans("[dur]", "Invis");
    inf.short_text   = tagged_jtrans("[dur]", "invisible");
    if (you.backlit())
    {
        inf.light_colour = DARKGREY;
        inf.short_text += jtrans_notrim(" (but backlit and visible)");
    }
    inf.long_text = you.backlit()
                    ? jtrans("You are invisible (but backlit and visible).")
                    : jtrans("You are invisible.");
    _mark_expiring(inf, dur_expiring(DUR_INVIS));
}

// 日本語: 「Charge」の部分を訳し、回転する記号だけを後ろに付ける
static vector<string> _charge_strings = { "-", "/", "|", "\\"};

static string _charge_text()
{
    static int charge_index = 0;
    charge_index = (charge_index + 1) % 4;
    return _charge_strings[charge_index];
}

static void _describe_channelled_spell(status_info& inf)
{
    const spell_type spell = (spell_type)you.attribute[ATTR_CHANNELLED_SPELL];
    if (spell == SPELL_NO_SPELL)
        return;

    const int turns = you.attribute[ATTR_CHANNEL_DURATION];

    switch (spell)
    {
        // It's only possible to hit the prop = 0 case if we reprint the
        // screen after the spell was cast but before the end of the
        // player's turn, which mostly happens in webtiles. Great!
        case SPELL_FLAME_WAVE:
            inf.light_colour = WHITE;
            inf.light_text   = tagged_jtrans("[dur]", "Wave") + string(max(turns - 1, 0), '+');
            break;

        case SPELL_SEARING_RAY:
            inf.light_colour = WHITE;
            inf.light_text   = tagged_jtrans("[dur]", "Ray") + string(max(turns - 1, 0), '+');
            break;

        case SPELL_MAXWELLS_COUPLING:
            inf.light_colour = LIGHTCYAN;
            inf.light_text   = tagged_jtrans("[dur]", "Charge") + _charge_text();
            break;

        case SPELL_CLOCKWORK_BEE:
            inf.light_colour = CYAN;
            inf.light_text = tagged_jtrans("[dur]", "Winding") + string(max(turns - 1, 0), '.');
            break;

        default:
            break;
    }
}

static void _describe_xom_blessing(status_info& inf)
{
    switch (you.attribute[ATTR_XOM_BLESSING])
    {
        case XOM_BLESSING_CLEAVE:
        {
            const brand_type brand = static_cast<brand_type>(you.props[XOM_CLEAVE_BRAND_KEY].get_int());
            // 日本語版: 属性名は短い訳を使い、先頭 1 文字(全角 1 字 = 幅 2)を添える
            const string brand_j = tagged_jtrans("[item adj terse]", brand_type_name(brand, true));
            const string suffix = chop_string(uppercase_first(brand_j), 2, false);
            inf.light_text = tagged_jtrans("[dur]", "Cleave+");
            inf.light_text_formatted = make_stringf(tagged_jtransc("[dur]", "<red>C<yellow>l<green>e<cyan>a<lightblue>v<magenta>e<lightmagenta>+<white>%s"),
                                                    suffix.c_str());
            inf.short_text = make_stringf(tagged_jtransc("[dur]", "blessing of cleaving (%s)"), brand_j.c_str());
        }
        break;

        case XOM_BLESSING_CHAOS_EISEGESIS:
            inf.light_text = tagged_jtrans("[dur]", "Eisegesis");
            inf.light_text_formatted = tagged_jtrans("[dur]", "<red>E<lightred>i<yellow>s<green>e<cyan>g<lightcyan>e<blue>s<magenta>i<lightmagenta>s");
            inf.short_text = make_stringf(tagged_jtransc("[dur]", "blessing of eisegesis (%s)"),
                                          spell_title_jc(static_cast<spell_type>(you.props[EISEGESIS_SPELL].get_int())));
            break;

        case XOM_BLESSING_GUARDIAN:
            inf.light_text = tagged_jtrans("[dur]", "Guardian");
            inf.light_text_formatted = tagged_jtrans("[dur]", "<red>G<lightred>u<yellow>a<green>r<lightgreen>d<blue>i<lightblue>a<lightmagenta>n");
            inf.short_text = make_stringf(tagged_jtransc("[dur]", "blessing of guardians (%s)"),
                                          mons_type_name_j(xom_guardian_type(), DESC_PLAIN).c_str());
            break;

        case XOM_BLESSING_SPELLSTRIDE:
            inf.light_text = tagged_jtrans("[dur]", "Spellstride");
            inf.light_text_formatted = tagged_jtrans("[dur]", "<red>S<lightred>p<yellow>e<green>l<lightgreen>l<lightcyan>s"
                                       "<cyan>t<blue>r<lightblue>i<magenta>d<lightmagenta>e");
            inf.short_text = make_stringf(tagged_jtransc("[dur]", "blessing of spellstride (%s)"),
                                          spell_title_jc(static_cast<spell_type>(you.props[XOM_SPELLSTRIDE_SPELL].get_int())));
            break;

        case XOM_BLESSING_MANNEQUINS:
        {
            const int count = you.props.exists(XOM_MANNEQUIN_TROUPE)
                                ? you.props[XOM_MANNEQUIN_TROUPE].get_vector().size() : 0;
            inf.light_text = tagged_jtrans("[dur]", count > 1 ? "Troupe+" : "Troupe");
            string count_msg = make_stringf("<lightblue>(+%d)</lightblue>", count);
            inf.light_text_formatted = make_stringf(tagged_jtransc("[dur]", "<red>T<yellow>r<green>o<cyan>u<lightblue>p<magenta>e %s"),
                                                    count > 0 ? count_msg.c_str() : "");
            inf.short_text = tagged_jtrans("[dur]", "blessing of mannequins");
            break;
        }

        case XOM_BLESSING_BATTLESHAPE:
        {
            const monster* shape = find_chaos_battleshape();
            const bool charged = shape && shape->has_ench(ENCH_SPELL_CHARGED);
            inf.light_text = tagged_jtrans("[dur]", "Battleshape");
            inf.light_text_formatted = make_stringf(tagged_jtransc("[dur]", "<red>B<lightred>a<yellow>t<green>t<lightgreen>l<cyan>e"
                                                    "<lightcyan>s<blue>h<lightblue>a<magenta>p<lightmagenta>e%s"),
                                                    charged ? "<white>!!!" : "");
            inf.short_text = tagged_jtrans("[dur]", "blessing of battleshape");
            break;
        }

        case XOM_BLESSING_PROTEAN:
            inf.light_text = tagged_jtrans("[dur]", "Protean");
            inf.light_text_formatted = tagged_jtrans("[dur]", "<red>P<yellow>r<green>o<cyan>t<blue>e<lightblue>a<magenta>n");
            inf.short_text = tagged_jtrans("[dur]", "blessing of protean form");
            break;

        case XOM_BLESSING_SNEAKY:
            inf.light_text = tagged_jtrans("[dur]", "Sneaky");
            inf.light_text_formatted = tagged_jtrans("[dur]", "<red>S<yellow>n<green>e<blue>a<lightblue>k<lightmagenta>y");
            inf.short_text = tagged_jtrans("[dur]", "blessing of disguise");
            break;

        default:
        break;
    }
}

/**
 * Does a given duration tick down simply over time?
 *
 * @param dur   The duration in question (e.g. DUR_PETRIFIED).
 * @return      Whether the duration's end_msg is non-null.
 */
bool duration_decrements_normally(duration_type dur)
{
    return _lookup_duration(dur)->decr.end.msg != nullptr;
}

/**
 * What message should a given duration print when it expires, if any?
 *
 * @param dur   The duration in question (e.g. DUR_PETRIFIED).
 * @return      A message to print for the duration when it ends.
 */
// 日本語訳(data-durations.txt)を引いて、呼び出し側に const char* で返すために
// 訳を保持しておく(map の要素は消さないのでポインタは無効にならない)
static const char *_duration_msg_j(const char *msg)
{
    if (!msg || !*msg)
        return msg;
    static map<string, string> cache;
    auto it = cache.find(msg);
    if (it == cache.end())
        it = cache.emplace(msg, jtrans(msg)).first;
    return it->second.c_str();
}

const char *duration_end_message(duration_type dur)
{
    return _duration_msg_j(_lookup_duration(dur)->decr.end.msg);
}

/**
 * What message should a given duration print when it passes its
 * expiring threshold, if any?
 *
 * @param dur   The duration in question (e.g. DUR_PETRIFIED).
 * @return      A message to print.
 */
const char *duration_expire_message(duration_type dur)
{
    return _duration_msg_j(_lookup_duration(dur)->decr.expire_msg.msg);
}

/**
 * How much should the duration be decreased by when it passes its
 * expiring threshold (to fuzz the remaining time), if at all?
 *
 * @param dur   The duration in question (e.g. DUR_PETRIFIED).
 * @return      A random value to reduce the remaining duration by; may be 0.
 */
int duration_expire_offset(duration_type dur)
{
    return _lookup_duration(dur)->decr.expire_msg.offset();
}

/**
 * At what number of turns remaining is the given duration considered to be
 * 'expiring', for purposes of messaging & status light colouring?
 *
 * @param dur   The duration in question (e.g. DUR_PETRIFIED).
 * @return      The maximum number of remaining turns at which the duration
 *              is considered 'expiring'; may be 0.
 */
int duration_expire_point(duration_type dur)
{
    return _lookup_duration(dur)->expire_threshold * BASELINE_DELAY;
}

/**
 * What channel should the duration messages be printed in?
 *
 * @param dur   The duration in question (e.g. DUR_PETRIFIED).
 * @return      The appropriate message channel, e.g. MSGCH_RECOVERY.
 */
msg_channel_type duration_expire_chan(duration_type dur)
{
    return _lookup_duration(dur)->decr.recovery ? MSGCH_RECOVERY
                                                : MSGCH_DURATION;
}

/**
 * If a duration has some special effect when ending, trigger it.
 *
 * @param dur   The duration in question (e.g. DUR_PETRIFIED).
 */
void duration_end_effect(duration_type dur)
{
    if (_lookup_duration(dur)->decr.end.on_end)
        _lookup_duration(dur)->decr.end.on_end();
}

// Order of 'priority' status lights, to be drawn left-to-right on the HUD.
// Any durations or statuses not listed here will be drawn afterward in enum order.
static const vector<unsigned int> important_statuses =
{
    STATUS_XOM_BLESSING,
    STATUS_TESSERACT,
    STATUS_ORB,
    STATUS_ZOT,
    STATUS_STAT_ZERO,
    DUR_PARALYSIS,
    DUR_CONF,
    DUR_PETRIFYING,
    DUR_PETRIFIED,
    DUR_BERSERK,
    DUR_TELEPORT,
    DUR_ENKINDLED,
    STATUS_MNEMOPHAGE,
    DUR_HASTE,
    DUR_SLOW,
    STATUS_SPEED,
    DUR_DEATHS_DOOR,
    DUR_BLINK_COOLDOWN,
    DUR_BERSERK_COOLDOWN,
    DUR_EXHAUSTED,
    DUR_WORD_OF_CHAOS_COOLDOWN,
    DUR_DEATHS_DOOR_COOLDOWN,
    DUR_QUAD_DAMAGE,
    STATUS_SERPENTS_LASH,
};

status_iterator::status_iterator()
    : current(0), in_priority_phase(true)
{
    done.reset(false);
}

status_iterator::operator bool() const
{
    return current <= STATUS_LAST_STATUS;
}

int status_iterator::operator *() const
{
    if (in_priority_phase)
        return important_statuses[current];
    return current;
}

const int* status_iterator::operator->() const
{
    return &current;
}

void status_iterator::operator ++()
{
    if (in_priority_phase)
    {
        done.set(important_statuses[current]);
        if (++current >= (int)important_statuses.size())
        {
            in_priority_phase = false;
            current = -1;
            ++(*this);
        }
    }
    else
    {
        if (current <= STATUS_LAST_STATUS)
            ++current;
        while (current <= STATUS_LAST_STATUS && done[current])
            ++current;
    }
}

void status_iterator::operator++(int)
{
    ++(*this);
}
