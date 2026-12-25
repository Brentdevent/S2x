main()
{
    replacefunc( maps\mp\mp_zombie_island_jumpscares::execute_ground_scare, ::executeGroundScare );
}

executeGroundScare( scare, animation )
{
    zombie = _id_054D::_id_90BA( "zombie_generic", scare._id_0186, "jumpscare", 0, 1, 1, "possum" );
    if ( isdefined( zombie ) )
    {
        zombie._id_6816 = 1;
        zombie maps\mp\mp_zombie_island_jumpscares::execute_frozen_state( scare._id_0186, self, animation );
    }

    // A failed spawn still needs to wake the controller so it can delete the scare model.
    if ( isdefined( self ) )
    {
        self notify( "jscare_zombie_unfrozen" );
    }
}
