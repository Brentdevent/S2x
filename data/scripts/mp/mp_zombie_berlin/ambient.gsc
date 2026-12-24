main()
{
    replacefunc( maps\mp\mp_zombie_berlin_aud::do_trippy_global_door_pound, ::doorPound );
    replacefunc( maps\mp\mp_zombie_berlin_aud::do_creepy_kid, ::creepyKid );
}

doorPound()
{
    wait 5;

    for ( ;; )
    {
        // The stock helper returns undefined when the server is empty.
        player = common_scripts\utility::random( level.players );
        if ( isdefined( player ) && level._id_11CB.trippy_global_random_stuff_enabled )
        {
            if ( !_id_0366::snd_is_level_wave_active() && getomnvar( "ui_zm_round_number" ) > 10 && !randomint( 100 ) )
            {
                _id_0380::_id_2888( "zmb_trippy_door_pound", player );
                return;
            }
        }

        wait 60;
    }
}

creepyKid()
{
    wait 5;

    for ( ;; )
    {
        wait( randomfloatrange( 90.0, 300.0 ) );

        player = common_scripts\utility::random( level.players );
        if ( !isdefined( player ) || !level._id_11CB.trippy_global_random_stuff_enabled || !_id_0378::_id_8D1B( 0.5 ) )
        {
            continue;
        }

        offset = ( randomfloatrange( 36, 360 ), randomfloatrange( 36, 360 ), 0 );
        alias = "zmb_creepy_kid_dist";
        if ( _id_0378::_id_8D1B( 0.5 ) )
        {
            alias = "zmb_creepy_vox_fx";
        }

        _id_0380::_id_2889( alias, player, player.origin + offset );
    }
}
