main()
{
    replacefunc( maps\mp\mp_zombie_dnk_code::water_trap, ::runWaterTrap );
}

runWaterTrap( trap )
{
    // The trap tracks the current owner, so the damage source can be reused.
    if ( !isdefined( level.trapwater ) )
    {
        level.trapwater = trap common_scripts\utility::spawn_tag_origin();
        level.trapwater._id_9CBB = "trap_ship_tilting_water";
        level.trapwater._id_9C92 = trap;
    }

    _id_0378::snd_message( "start_water_trap", trap );
    destination = undefined;

    if ( isdefined( trap.target ) )
    {
        targets = common_scripts\utility::getstructarray( trap.target, "targetname" );
        foreach ( target in targets )
        {
            if ( isdefined( target.script_noteworthy ) && target.script_noteworthy == "activate_model_dest" )
            {
                destination = target;
            }
        }
    }

    trap thread maps\mp\mp_zombie_dnk_code::water_trap_rotate_lever( trap.modelent.angles, destination );
    trap thread maps\mp\mp_zombie_dnk_code::water_trap_damage();
}
