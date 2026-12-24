main()
{
    replacefunc( maps\mp\_events_z::zombies_multikill, ::trackMultikill );
    replacefunc( maps\mp\_events_z::report_weapons_used, ::reportWeaponsUsed );
}

trackMultikill( zombie, weapon, meansOfDeath )
{
    if ( !isdefined( self.playerzombiemultikills ) )
    {
        self.playerzombiemultikills = [];
    }

    kill = [];
    kill["zombie_type"] = zombie._id_0A4B;
    kill["weapon"] = maps\mp\_utility::_id_4431( weapon );
    kill["means_of_death"] = meansOfDeath;
    kill["origin"] = zombie.origin;
    self.playerzombiemultikills = common_scripts\utility::_id_0F6F( self.playerzombiemultikills, kill );

    if ( common_scripts\utility::_id_562E( self.starttrackingmultikill ) )
    {
        return 0;
    }

    self.starttrackingmultikill = 1;

    // Disconnect ends the stock reporter during its three-frame wait. The death callback still needs a boolean.
    qualified = self maps\mp\_events_z::contracts_report_player_multikills();
    return isdefined( qualified ) && qualified;
}

reportWeaponsUsed()
{
    self endon( "disconnect" );
    self notify( "new_report_weapons_used" );
    self endon( "new_report_weapons_used" );

    waitframe();

    self.recent_weapon_damage = common_scripts\utility::array_remove_duplicates( self.recent_weapon_damage );
    self notify( "weapons_used", self.recent_weapon_damage, self.recent_weapon_locs );
    self.recent_weapon_damage = [];
    self.recent_weapon_locs = [];
}
