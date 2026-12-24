init()
{
    // Ship checks this debug flag when building the speaker list but never initializes it.
    singleSpeakerFlag = "flag_debug_single_speaker";
    if ( !isdefined( level._id_3C77 ) || !isdefined( level._id_3C77[singleSpeakerFlag] ) )
    {
        common_scripts\utility::flag_init( singleSpeakerFlag );
    }
}
