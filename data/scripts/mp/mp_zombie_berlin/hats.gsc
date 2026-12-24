main()
{
    replacefunc( maps\mp\mp_zombie_berlin_ee_hc::hat_check_player_disconnect, ::watchHat );
}

watchHat()
{
    for ( ;; )
    {
        event = self common_scripts\utility::waittill_any_return( "disconnect", "death" );

        // The script field is still readable on disconnect, but the player is no longer writable.
        if ( isdefined( self.hat_inventory ) && self.hat_inventory != "empty" )
        {
            returnHat( self.hat_inventory );
        }

        if ( event == "disconnect" || !isdefined( self ) )
        {
            return;
        }

        self.hat_inventory = "empty";
    }
}

returnHat( hat )
{
    switch ( hat )
    {
        case "hat_1":
            spawnHat = maps\mp\mp_zombie_berlin_ee_hc::hat_spawn;
            break;
        case "hat_2":
            spawnHat = maps\mp\mp_zombie_berlin_ee_hc::hat_spawn_2;
            break;
        case "hat_3":
            spawnHat = maps\mp\mp_zombie_berlin_ee_hc::hat_spawn_3;
            break;
        case "hat_4":
            spawnHat = maps\mp\mp_zombie_berlin_ee_hc::hat_spawn_4;
            break;
        case "hat_5":
            spawnHat = maps\mp\mp_zombie_berlin_ee_hc::hat_spawn_5;
            break;
        default:
            return;
    }

    // Re-enabling the trigger would otherwise restore its old position over the new random spawn.
    trigger = getent( hat + "_trig", "targetname" );
    trigger._id_7AC4 = undefined;
    level thread [[ spawnHat ]]();
}
