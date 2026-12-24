init()
{
    // Zombies skips the MP bot setup, but the rank script still requests bot XP and prestige.
    if ( !isdefined( level.bot_funcs ) || !isdefined( level.bot_funcs["bot_get_rank_xp_and_prestige"] ) )
    {
        level.bot_funcs["bot_get_rank_xp_and_prestige"] = ::getBotRankXPAndPrestige;
    }

    for ( ;; )
    {
        level waittill( "connected", player );

        // Scoring uses the role's ability cost even for bots, which skip the stock role setup.
        if ( isbot( player ) && !isdefined( player._id_7ECB ) )
        {
            _id_054B::onplayerconnect( player );
        }
    }
}

getBotRankXPAndPrestige()
{
    // MP rolls ranks 50-54 for Veteran. The Tortured Path table ends at 49.
    // The stock callback caches XP by difficulty and rolls prestige separately.
    if ( !isdefined( level.ranktable[54] ) && self botisrandomized() && self botgetdifficulty() == "veteran" &&
         !isdefined( self.pers["bot_rank_veteran"] ) )
    {
        self.pers["bot_rank_veteran"] = maps\mp\gametypes\_rank::getrankinfomaxxp( level.maxrank );
    }

    return self maps\mp\bots\_bots::bot_get_rank_xp_and_prestige();
}
