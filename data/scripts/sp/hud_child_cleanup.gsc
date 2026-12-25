main()
{
    replacefunc( maps\_hud_util::removechild, scripts\shared\hud_child_cleanup::removeChild );
    replacefunc( maps\_hud_util::destroyelem, ::destroyElem );
}

destroyElem()
{
    if ( isdefined( self.children ) && self.children.size )
    {
        // Reparenting changes the child list, so collect the live children first.
        children = [];
        for ( i = 0; i < self.children.size; i++ )
        {
            child = self.children[i];
            if ( isdefined( child ) )
            {
                children[children.size] = child;
            }
        }

        for ( i = 0; i < children.size; i++ )
        {
            children[i] maps\_hud_util::setparent( self.parent );
        }
    }

    if ( isdefined( self.elemtype ) && self.elemtype == "bar" )
    {
        self.bar destroy();
    }

    self destroy();
}
