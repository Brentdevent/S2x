muteAudioUntilGameStarts( submix )
{
    self endon( "disconnect" );
    self clientaddsoundsubmix( submix );

    // The initial spawn can clear the lock, so the maps reapply it every frame.
    while ( !level.gamehasstarted )
    {
        self freezecontrols( 1 );
        self allowfire( 0 );
        self disableoffhandweapons();
        self disableoffhandsecondaryweapons();
        waitframe();
    }

    self freezecontrols( 0 );
    self allowfire( 1 );
    self enableoffhandweapons();
    self enableoffhandsecondaryweapons();
    self clientclearsoundsubmix( submix );
}
