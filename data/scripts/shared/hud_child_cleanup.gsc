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
