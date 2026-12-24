main()
{
    replacefunc( _id_0366::snd_level_handle_zombie_wave_ended, ::handleWaveEndAudio );
    replacefunc( maps\mp\zombies\_zombies_audio::play_level_start_vox, ::playLevelDialogue );
}

handleWaveEndAudio()
{
    for ( ;; )
    {
        level waittill( "zombie_wave_ended" );
        level._id_071D._id_A974 = 0;

        foreach ( player in level.players )
        {
            if ( isdefined( player ) )
            {
                player playWaveEndAudio();
            }
        }
    }
}

playWaveEndAudio()
{
    // Cancel only this player's delayed intermission music and map callback.
    self endon( "disconnect" );
    _id_0366::_id_8E4E();
    _id_0378::snd_message( "wave_end" );
}

playLevelDialogue()
{
    level thread _id_054E::_id_8A52();
    wait 1;

    if ( isdefined( level._id_AB0F ) )
    {
        level thread [[ level._id_AB0F ]]();
    }
    else if ( level.players.size == 1 )
    {
        speaker = level.players[randomintrange( 0, level.players.size )];
        speaker thread _id_054E::_id_277D( "general", "intro" );
    }
    else
    {
        level thread _id_054E::_id_74EA( "wave1", 1, 2, 0, 3 );
    }

    level._id_AB3E = 0;

    for ( ;; )
    {
        level waittill( "zombie_wave_started" );
        wait 1;

        // Stock marks the start line handled unless the map callback says otherwise.
        handled = 1;
        if ( isdefined( level._id_AB10 ) )
        {
            handled = [[ level._id_AB10 ]]( handled );
        }

        if ( !handled && level._id_A980 > 1 && level.players.size )
        {
            speaker = level.players[randomintrange( 0, level.players.size )];
            speaker _id_054E::_id_277D( "general", "wave_start" );
        }

        level waittill( "zombie_wave_ended" );
        playLine = 1;
        if ( isdefined( level._id_AB12 ) )
        {
            playLine = [[ level._id_AB12 ]]();
        }

        played = 0;
        if ( playLine )
        {
            wait 1;

            // The last player can leave during the delay. Pick from the current roster.
            if ( !level.players.size )
            {
                continue;
            }

            speaker = level.players[randomintrange( 0, level.players.size )];
            played = speaker _id_054E::_id_277D( "general", "wave_end" );
            if ( played )
            {
                speaker common_scripts\utility::waittill_notify_or_timeout( "done_speaking", 6 );
                wait 1;
            }
        }

        if ( isdefined( level._id_AB1F ) )
        {
            played = [[ level._id_AB1F ]]( played );
        }

        if ( level.players.size && !_id_054E::_id_74ED() && !played )
        {
            _id_054E::_id_74E9();
        }
    }
}
