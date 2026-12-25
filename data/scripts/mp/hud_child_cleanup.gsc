main()
{
    replacefunc( maps\mp\gametypes\_hud_util::addchild, ::addChild );
    replacefunc( maps\mp\gametypes\_hud_util::removechild, ::removeChild );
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

removeChild( child )
{
    child.parent = undefined;

    // Destruction can leave dead entries at the end even in a frame we already cleaned.
    last = self.children.size - 1;
    while ( last > child.index && !isdefined( self.children[last] ) )
    {
        self.children[last] = undefined;
        last--;
    }

    if ( last != child.index )
    {
        sibling = self.children[last];
        self.children[child.index] = sibling;
        sibling.index = child.index;
    }

    self.children[last] = undefined;
    child.index = undefined;
}
