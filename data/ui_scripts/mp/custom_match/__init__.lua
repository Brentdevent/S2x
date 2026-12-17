if game:issingleplayer() then
	return
end

CustomMatch = CustomMatch or {}

if Engine.InFrontend() then
	package.loaded["custom_match.maps"] = nil
	require( "custom_match.maps" )
end

if Engine.IsZombiesMode() then
	if Engine.InFrontend() then
		package.loaded["custom_match.zombies"] = nil
		require( "custom_match.zombies" )
	end
	return
end

-- Rank presentation also applies to the in-game scoreboard.
package.loaded["custom_match.ranks"] = nil
package.loaded["custom_match.loadouts"] = nil
require( "custom_match.ranks" )
require( "custom_match.loadouts" )

if not Engine.InFrontend() then
	return
end

package.loaded["custom_match.progression"] = nil
package.loaded["custom_match.setup"] = nil
require( "custom_match.progression" )
require( "custom_match.setup" )
