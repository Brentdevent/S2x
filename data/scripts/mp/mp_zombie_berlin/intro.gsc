main()
{
    replacefunc( maps\mp\mp_zombie_berlin::mute_audio_on_intro, ::muteAudioOnIntro );
}

muteAudioOnIntro()
{
    self scripts\mp\zombies\intro::muteAudioUntilGameStarts( "berl_intro_movie" );
}
