main()
{
    replacefunc( maps\mp\mp_zombie_descent::mute_audio_on_intro, ::muteAudioOnIntro );
}

muteAudioOnIntro()
{
    self endon( "disconnect" );
    self clientaddsoundsubmix( "intro_movie" );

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
    self clientclearsoundsubmix( "intro_movie" );
}
