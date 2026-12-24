main()
{
    replacefunc( maps\mp\mp_zombie_island_cart::handle_pomel_room_enter, ::enterPommelRoom );
    replacefunc( maps\mp\mp_zombie_island_cart::run_pomel_exit, ::runPommelExit );
    replacefunc( maps\mp\mp_zombie_island_cart::pomel_launch, ::launchFromPommelRoom );
    replacefunc( maps\mp\zombies\zombie_assassin_shellshock::do_jack_blood_beam, ::jackBloodBeam );
}

createRoomMover( destination, duration )
{
    // Disconnect ends the player's travel script before it can delete the mover.
    mover = spawn( "script_model", self.origin );
    mover thread maps\mp\zombies\_util::delete_on_notification( self, "disconnect" );
    mover moveto( destination, duration );
    return mover;
}

fadeFromBlack( duration )
{
    // The stock fade destroys the player's HUD element after a wait.
    self endon( "disconnect" );
    animscripts\notetracks_common::do_fade_from_black( duration );
}

enterPommelRoom( dropoff )
{
    self endon( "disconnect" );
    self.abandonedcarride = 1;
    self.isenteringpommelroom = 1;
    self notify( "enter_pomel" );

    door = common_scripts\utility::getstruct( "zmb_island_secret_teleport_gravity_struct", "targetname" );
    duration = distance( self.origin, door.origin ) / 335;
    thread animscripts\notetracks_common::_id_30B4( duration / 2 );

    mover = createRoomMover( door.origin, duration );
    mover.angles = self.angles;
    self setplayerangles( vectortoangles( door.origin - self.origin ) );
    self playerlinkto( mover );
    mover rotateto( vectortoangles( door.origin - mover.origin ), duration / 1.1 );
    wait( duration / 2 );

    thread fadeFromBlack( duration / 2 );
    self setplayerangles( ( self.angles[0], self.angles[1] + 180, self.angles[2] ) );
    thread maps\mp\mp_zombie_island_cart::cancel_screen_fade();
    maps\mp\mp_zombie_island_cart::set_has_left_cart( dropoff, 0 );
    wait( duration );

    self unlink();
    mover delete();
    self.isenteringpommelroom = 0;
    childthread maps\mp\mp_zombie_island_cart::killzombiesonisland();
}

runPommelExit( launchers )
{
    _id_0378::snd_message( "pagen_room_flush_begin" );
    level thread common_scripts\_exploder::activate_clientside_exploder( 216, [ self ] );
    wait 0.4;

    if ( isdefined( self ) )
    {
        maps\mp\mp_zombie_island_cart::pomel_launch( common_scripts\utility::random( launchers ) );
    }

    // A disconnect during launch still returns here for the room vacancy check.
    if ( isdefined( self ) )
    {
        self.isflushing = 0;
    }

    maps\mp\mp_zombie_island_cart::respawn_pommel_room_zombies_if_player_vacant();
}

launchFromPommelRoom( launcher )
{
    self endon( "disconnect" );

    speed = 195;
    duration = distance( launcher.vec_point_1, launcher.vec_point_2 ) / speed;
    direction = launcher.vec_point_2 - launcher.vec_point_1;
    thread animscripts\notetracks_common::_id_30B4( duration / 2 );
    wait( duration / 2 );
    waitframe();

    self setorigin( launcher.vec_point_1 );
    mover = createRoomMover( launcher.vec_point_2, duration );
    self setplayerangles( vectortoangles( direction ) );
    self playerlinkto( mover );
    maps\mp\mp_zombie_island_fog_zones::set_should_restore_fog_vision_isolated_room();
    thread fadeFromBlack( duration / 2 );
    wait( duration );

    _id_0378::snd_message( "pagen_room_flush_end" );
    self unlink();
    mover delete();
    self setvelocity( speed * vectornormalize( direction ) );
}

jackBloodBeam( target )
{
    target endon( "death" );
    target.isjackbloodbuffed = 1;
    target.zombie_shielding_func = undefined;

    anchor = spawn( "script_model", self.origin );
    anchor setmodel( "tag_origin" );
    anchor endon( "death" );
    anchor thread cleanupBeam( self, target );
    waitframe();

    playfx( common_scripts\utility::getfx( "stunning_burst" ), self.origin );
    anchor.beamEffect = _func_382( "zmb_geistkraft_reg_beam_med", anchor, "tag_origin", target, "j_neck" );
    target thread _id_0378::snd_message( "aud_wonder_weapon_electrocute_strt" );
    wait 0.75;

    target thread _id_0378::snd_message( "aud_wonder_weapon_electrocute_end" );
    playfx( common_scripts\utility::getfx( "zmb_isl_med_trap_gib_rnr" ), target.origin );
    target dodamage( target.health + 1, self.origin, undefined, undefined, "MOD_PROJECTILE", "fliegerfaust_zm" );
    anchor notify( "beam_finished" );
}

cleanupBeam( jack, target )
{
    // Even the beam's own damage can end the attack before it reaches beam_finished.
    common_scripts\utility::waittill_any_ents( self, "beam_finished", target, "death", target, "entitydeleted",
        jack, "jack_exploded", jack, "death", jack, "entitydeleted" );

    if ( isdefined( self.beamEffect ) )
    {
        self.beamEffect delete();
    }

    self delete();
}
