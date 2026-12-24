main()
{
    replacefunc( maps\mp\mp_zombie_descent::trap_archives_spikes_run, ::runArchivesSpikes );
}

runArchivesSpikes( trap )
{
    // The last sweep can still deal damage after cooldown starts.
    if ( !isdefined( level.traparchivespikes ) )
    {
        level.traparchivespikes = trap common_scripts\utility::spawn_tag_origin();
        level.traparchivespikes._id_9CBB = "trap_archives_spikes";
        level.traparchivespikes._id_9C92 = trap;
    }

    trap maps\mp\mp_zombie_descent::trap_archives_spikes_handle_damage();
    trap.isactive = 0;
}
