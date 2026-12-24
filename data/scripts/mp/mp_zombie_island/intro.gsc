main()
{
    replacefunc( maps\mp\mp_zombie_island::mute_audio_on_intro, ::muteAudioOnIntro );
    replacefunc( maps\mp\zquests\casual\island_ee_main::beachassaultfadein, ::beachAssaultFadeIn );
    replacefunc( maps\mp\zquests\casual\island_ee_main::start_intro_sprint, ::startIntroSprint );
    replacefunc( maps\mp\zquests\casual\island_ee_main::vo_beach_turrets_nags_check, ::checkBeachTurrets );
}

init()
{
    // The map registers its audio callbacks after init, before the first connection.
    level waittill( "connected" );

    // Keep the stock death callbacks in order. Only the sound callback needs a listener.
    foreach ( index, callback in level._id_376B )
    {
        if ( callback == _id_0366::_id_8E2E )
        {
            level._id_376B[index] = ::playZombieDeathAudio;
            break;
        }
    }
}

playZombieDeathAudio( inflictor, attacker, damage, meansOfDeath, weapon, direction, hitLocation, timeOffset, duration )
{
    if ( isdefined( level.players[0] ) )
    {
        self _id_0366::_id_8E2E( inflictor, attacker, damage, meansOfDeath, weapon, direction, hitLocation, timeOffset, duration );
    }
}

muteAudioOnIntro()
{
    self endon( "disconnect" );
    self clientaddsoundsubmix( "isl_intro_movie" );

    while ( !level.gamehasstarted )
    {
        waitframe();
    }

    self clientclearsoundsubmix( "isl_intro_movie" );
}

beachAssaultFadeIn()
{
    self endon( "disconnect" );

    if ( common_scripts\utility::_id_3C77( "frontline_zombies_spawned" ) )
    {
        return;
    }

    self._id_6772 = newclienthudelem( self );
    self._id_6772 setshader( "black", 640, 480 );
    self._id_6772.sort = 999;
    self._id_6772._id_00C6 = "fullscreen";
    self._id_6772._id_01CA = "fullscreen";
    self._id_6772.foreground = 0;

    while ( !level.gamehasstarted )
    {
        waitframe();
    }

    common_scripts\utility::_id_3C9F( "frontline_zombies_spawned" );

    // Keep the delayed HUD destroy under this player's disconnect guard.
    animscripts\notetracks_common::do_fade_from_black( 1.15 );
}

startIntroSprint()
{
    level endon( "zombies_manual_start" );

    if ( level.players.size < 2 )
    {
        return;
    }

    sprinters = [];
    delay = 0.7;
    wait 2;

    while ( sprinters.size < 10 && isdefined( level.players[0] ) )
    {
        zombies = _id_0547::_id_408F();
        candidates = common_scripts\utility::_id_0F7D( zombies, sprinters );
        closest = common_scripts\utility::_id_4461( level.players[0].origin, candidates );

        if ( isdefined( closest ) )
        {
            closest._id_6941 = 1;
            sprinters = common_scripts\utility::_id_0F6F( sprinters, closest );
        }

        wait( delay );
        delay = max( 0.1, delay - 0.1 );
    }
}

checkBeachTurrets()
{
    level endon( "flag Explore the Beach Survive the Beach" );
    wait 15;

    level.turrets_to_check = int( min( level.players.size, 2 ) );
    if ( !level.turrets_to_check )
    {
        return;
    }

    for ( i = 0; i < level.turrets_to_check; i++ )
    {
        player = level.players[i];
        player.using_turret = player isusingturret();
    }

    // The stock reminder uses the last of the checked players.
    lastPlayer = level.players[level.turrets_to_check - 1];
    if ( !lastPlayer.using_turret && !common_scripts\utility::_id_3C77( "flag Explore the Beach Survive the Beach" ) )
    {
        _id_0367::snd_zmb_plr_dlg_play_line_on_each_player( "mg42nag__both" );
    }
}
