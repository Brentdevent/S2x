main()
{
    if ( !hasusermaploadingcinematic() )
    {
        return;
    }

    level thread watchPlayers();
}

watchPlayers()
{
    level endon( "game_ended" );

    for ( ;; )
    {
        level waittill( "connected", player );
        player thread protectLoadingCinematic();
    }
}

protectLoadingCinematic()
{
    self endon( "disconnect" );
    self endon( "death" );
    level endon( "game_ended" );

    // Zombies locks controls on connect, but the initial spawn can clear
    // that lock. Reuse its per-player reply, timeout and release logic.
    self waittill( "zombie_player_spawn_finished" );

    if ( isdefined( self.last_known_loading_cinematic_state ) && self.last_known_loading_cinematic_state )
    {
        self maps\mp\gametypes\zombies::nocontrolduringcinematic();
    }
}
