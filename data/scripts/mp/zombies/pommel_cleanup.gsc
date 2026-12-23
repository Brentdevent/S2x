main()
{
    replacefunc( maps\mp\zombies\weapons\_zombie_aoe_grenade::handle_pommel_energy_field, ::handlePommelEnergyField );
}

handlePommelEnergyField( pommel )
{
    effect = spawnlinkedfx( common_scripts\utility::getfx( "zmb_pommel_energy_field" ), pommel.tag_origin, "TAG_ORIGIN" );
    _id_0378::snd_message( "zmb_pomel_grenade_force_field", pommel.origin );
    triggerfx( effect );

    // The stock player thread ends on disconnect or when a new tracker starts.
    level thread cleanupPommel( self, pommel, pommel.tag_origin, effect );
    return effect;
}

cleanupPommel( player, pommel, anchor, effect )
{
    common_scripts\utility::waittill_any_ents( player, "disconnect", player, "new_pommel_tracking",
        pommel, "death", pommel, "entitydeleted" );

    if ( isdefined( effect ) )
    {
        effect delete();
    }

    // The anchor is a separate model and survives normal retrieval.
    if ( isdefined( anchor ) )
    {
        anchor delete();
    }

    if ( !isdefined( pommel ) )
    {
        return;
    }

    level.zmb_active_pommel_grenades = common_scripts\utility::array_remove( level.zmb_active_pommel_grenades, pommel );
    pommel hide();

    // The stock field timer still needs the model to signal its completion.
    pommel common_scripts\utility::ent_flag_wait( "pommel_stone_running" );
    pommel delete();
}
