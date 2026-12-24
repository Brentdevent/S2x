main()
{
    replacefunc( maps\mp\mp_zombie_dig_02_trap::trap_altar_spikes, ::runAltarSpikes );
}

runAltarSpikes( trap )
{
    // Keep the damage source across activations so pending hits retain their attacker.
    if ( !isdefined( level.trap_altar_spikes ) )
    {
        level.trap_altar_spikes = trap common_scripts\utility::spawn_tag_origin();
        level.trap_altar_spikes._id_9CBB = "trap_altar_spikes";
        level.trap_altar_spikes._id_9C92 = trap;
    }

    trap thread maps\mp\mp_zombie_dig_02_trap::trap_altar_spikes_handle_damage();
}
