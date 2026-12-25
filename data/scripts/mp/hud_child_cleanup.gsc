main()
{
    replacefunc( maps\mp\gametypes\_hud_util::addchild, ::addChild );
    replacefunc( maps\mp\gametypes\_hud_util::removechild, scripts\shared\hud_child_cleanup::removeChild );
}

addChild( child )
{
    child.index = self.children.size;
    self.children[self.children.size] = child;

    removeDestroyedChildren();
}

removeDestroyedChildren()
{
    // Match campaign by cleaning each parent on its first addition per frame.
    now = gettime();
    if ( isdefined( self.childchecktime ) && self.childchecktime == now )
    {
        return;
    }

    self.childchecktime = now;
    children = [];

    foreach ( child in self.children )
    {
        if ( !isdefined( child ) )
        {
            continue;
        }

        child.index = children.size;
        children[children.size] = child;
    }

    self.children = children;
}
