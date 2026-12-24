main()
{
    replacefunc( maps\mp\mp_zombie_windmill::mute_audio_on_intro, ::muteAudioOnIntro );
}

muteAudioOnIntro()
{
    self scripts\mp\zombies\intro::muteAudioUntilGameStarts( "windmill_intro_movie" );
}
