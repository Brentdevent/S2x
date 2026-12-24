main()
{
    replacefunc( _id_056D::_id_5867, ::isSpawningPaused );
    replacefunc( _id_056D::_id_66D7, ::peekNextWave );
}

isSpawningPaused()
{
    // Let the stock spawn loop wait without consuming the queue or advancing the wave.
    return !level.players.size || common_scripts\utility::_id_562E( level._id_ABE2 );
}

peekNextWave()
{
    if ( level._id_ABEC maps\mp\_utility::_id_5DCB() > 0 )
    {
        return level._id_ABEC maps\mp\_utility::_id_5DC9()._id_A97C;
    }

    if ( level._id_ABED maps\mp\_utility::_id_5DCB() > 0 )
    {
        return level._id_ABED maps\mp\_utility::_id_5DC9()._id_A97C;
    }

    // Objective completion and the between-wave check can bypass the spawn pause.
    // Preview the same increment as the stock refill without indexing a zero-player table.
    if ( !level.players.size && level._id_AC12 maps\mp\_utility::_id_5DCB() == 0 )
    {
        if ( !isdefined( level._id_A981 ) )
        {
            return 1;
        }

        return level._id_A981 + 1;
    }

    _id_056D::_id_7B87();

    if ( level._id_AC12 maps\mp\_utility::_id_5DCB() > 0 )
    {
        return level._id_AC12 maps\mp\_utility::_id_5DC9()._id_A97C;
    }
}

init()
{
    // The map registers its audio callbacks after init, before the first connection.
    level waittill( "connected" );

    // Keep the stock death callbacks in order. Only the sound callback needs a listener.
    foreach ( index, callback in level._id_376B )
    {
        if ( callback == _id_0366::_id_8E2E )
        {
            level._id_376B[index] = ::playZombieDeathAudio;
            break;
        }
    }
}

playZombieDeathAudio( inflictor, attacker, damage, meansOfDeath, weapon, direction, hitLocation, timeOffset, duration )
{
    if ( isdefined( level.players[0] ) )
    {
        self _id_0366::_id_8E2E( inflictor, attacker, damage, meansOfDeath, weapon, direction, hitLocation, timeOffset, duration );
    }
}
