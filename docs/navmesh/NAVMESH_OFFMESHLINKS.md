# Nav Areas Off-Mesh Connections

Off-mesh connections allows creating less restricted connections between two nav areas.

## Commands

| Command | Arguments | Description |
|:---:|:---:|:---:|
| sm_nav_offmesh_list_all_types | None | Lists all available offmesh connection types. |
| sm_nav_offmesh_connect | (Link type ID) | Creates a new offmesh connection with the given type numeric ID. |
| sm_nav_offmesh_disconnect | (Link type ID) | Removes a offmesh connection with the given type numeric ID. |
| sm_nav_offmesh_purge | None | Removes all off-mesh connections from a specific area. |
| sm_nav_offmesh_set_origin | None | Sets the starting point when creating new links. |
| sm_nav_offmesh_warp_to_origin | None | Teleports you to the starting point used for new links. |
| sm_nav_auto_create_teleports | None | Automatically creates off-mesh connection on trigger_teleport entities. |

## Creating Off-Mesh Connections

To create an off-mesh connection from area A to area B, you need to first use `sm_nav_mark` to mark the starting (A) area.    
Then use the `sm_nav_offmesh_set_origin` command to mark the off-mesh connection starting position. This position doesn't have to be inside the starting area however make sure the bots can reach it via walking.    
The area currently under your crosshair will be the destination (B) area and your current position will be used as the destination position.   
To finish creating an off-mesh link, use the `sm_nav_offmesh_connect <Link type numeric ID>` to create the connection.     

## Removing Off-Mesh Connections

To remove an off-mesh connection from area A to area B.
Mark the starting area (A) with `sm_nav_mark` and then while the destination (B) area is currently under your crosshair, type the following command: `sm_nav_offmesh_disconnect <Link type numeric ID>`.    

## Current Off-Mesh Connection Types

Note: `sm_nav_offmesh_list_all_types` will always list all available link types.

| Link Name | Link ID | Purpose |
|:---:|:---:|:---:|
| Ground | 1 | A simple ground link that tells the bots they can simply walk in a straight line. |
| Teleport | 2 | Bots can go to the other area via map based teleporters (trigger_teleport) entities. Very low cost to traverse. |
| Blast Jump | 3 | Bots can perform a blast jump (rocket jump/sticky jump/grenade jump) here. |
| Double Jump | 4 | Bots can perform a double jump here. |
| Jump Over Gap | 5 | Bots can perform a jump over gap here. |
| Climb Up | 6 | Bots can perform a climb/simple jump over here. |
| Drop From Ledge | 7 | Bots can drop from a ledge here. |
| Grappling Hook | 8 | Bots can use a grappling hook here. |
| Catapult | 9 | Bots can get launched here. |
| Strafe Jump | 10 | Bots can perform a strafe jump here. |
| Push Ladder | 11 | Ladder made using trigger_push or other push entities. Common in games like Team Fortress 2. |
| Cheat Teleport | 12 | Teleports the bots to the link end position. Does nothing if teleport is not supported in the current game. |

## Link Placement Tips

Finding the ideal position for the off-mesh link start and end position requires a bit of trial and error.    
For **Teleport** link types, place the link start at inside the teleporter's trigger entity.    
For **Grappling Hook** link types, the bot will aim the grappling hook slightly above the end position.    
For **Catapult** link types, the link start should be placed outside the catapult's trigger entity.    
