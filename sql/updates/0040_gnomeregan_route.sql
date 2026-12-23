-- Gnomeregan: the route had seven stops and no path anchors, and three of its walks found no path (the gear hall to Blastmaster Emi Shortfuse, her corridor to Electrocutioner 6000, and from him to Crowd Pummeler 9-60): each is far longer than one path query follows. Path anchors now lead the way, a leg of about 50 to 260 yards of path each, and every anchor lies on the navigation mesh.
-- The Emi event comes first (her corridor branches off the entrance tunnel before the ramp down to Viscous Fallout), then Viscous Fallout, Electrocutioner 6000, Crowd Pummeler 9-60, the Dark Iron Ambassador and Mekgineer Thermaplugg.
-- The Final Chamber door in front of Mekgineer Thermaplugg is a door row (the leader opens it by hand). The Workshop Door is on none of the legs. The six buttons of the Thermaplugg fight are only noted.
-- Replaces the Gnomeregan route.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(14,90,0,'Gnomeregan','-',1,'optional','Gnomeregan path entrance tunnel',1,-404.9,43.3,-154.8,'path anchor: first leg of the way from the entrance to the west tunnel'),
(14,90,0,'Gnomeregan','-',2,'optional','Gnomeregan path west tunnel',1,-465.4,44.8,-154.7,'path anchor: west end of the entrance tunnel; the side corridor to Emi branches south from here'),
(14,90,0,'Gnomeregan','-',3,'optional','Gnomeregan path side corridor north',1,-522.2,14.1,-156.5,'path anchor: north end of the side corridor to Emi'),
(14,90,0,'Gnomeregan','-',4,'optional','Gnomeregan path side corridor middle',1,-528.4,-77.1,-153.2,'path anchor: middle of the side corridor to Emi'),
(14,90,0,'Gnomeregan','-',5,'optional','Gnomeregan path side corridor south',1,-516.4,-118.2,-156.1,'path anchor: south end of the side corridor; Emi stands 20 yd on'),
(14,90,0,'Gnomeregan','-',6,'event','Blastmaster Emi Shortfuse',7998,-514.9,-138.5,-152.4,'Grubbis event: a player takes her gossip option and Emi walks the corridor north with waves from both sides; Grubbis comes with the last wave (script-spawned)'),
(14,90,0,'Gnomeregan','-',7,'event','Grubbis',7361,NULL,NULL,NULL,''),
(14,90,0,'Gnomeregan','-',8,'optional','Gnomeregan path side corridor way back',1,-533.4,-36.7,-153.2,'path anchor: the way back from Emi up the side corridor (a shorter leg for the pathfinder than the walk straight back to the junction)'),
(14,90,0,'Gnomeregan','-',9,'optional','Gnomeregan path tunnel junction',1,-497,56.6,-157,'path anchor: where the side corridor meets the entrance tunnel; the long walk north starts here'),
(14,90,0,'Gnomeregan','-',10,'optional','Gnomeregan path north corridor',1,-503.4,145.4,-154.7,'path anchor: north corridor above the ramp'),
(14,90,0,'Gnomeregan','-',11,'optional','Gnomeregan path ramp foot',1,-520.6,201.7,-192.2,'path anchor: foot of the spiral ramp that leads down to the gear hall (the ramp winds out and back; the path is more than twice the straight line)'),
(14,90,0,'Gnomeregan','-',12,'optional','Gnomeregan path gear hall west',1,-546.2,142.1,-202.2,'path anchor: west side of the gear hall'),
(14,90,0,'Gnomeregan','-',13,'optional','Gnomeregan path gear hall east',1,-507.8,95.8,-208.3,'path anchor: east side of the gear hall'),
(14,90,0,'Gnomeregan','-',14,'optional','Viscous Fallout',7079,-471.4,48.5,-208,'Hall of Gears'),
(14,90,0,'Gnomeregan','-',15,'optional','Gnomeregan path gear hall north',1,-453.2,134.2,-209.9,'path anchor: the hall leads north towards the sentry halls'),
(14,90,0,'Gnomeregan','-',16,'optional','Gnomeregan path sentry hall south',1,-448,214.8,-207.9,'path anchor: south end of the sentry halls'),
(14,90,0,'Gnomeregan','-',17,'optional','Gnomeregan path sentry hall north',1,-468.4,264.9,-207.9,'path anchor: north end of the sentry halls'),
(14,90,0,'Gnomeregan','-',18,'optional','Gnomeregan path lower ramp',1,-532.5,297.7,-212.1,'path anchor: top of the ramp that leads down to the lower hall'),
(14,90,0,'Gnomeregan','-',19,'optional','Gnomeregan path lower ramp foot',1,-548.9,349.9,-230.3,'path anchor: foot of the lower ramp'),
(14,90,0,'Gnomeregan','-',20,'optional','Gnomeregan path lower hall west',1,-532.4,408,-230.6,'path anchor: lower hall west'),
(14,90,0,'Gnomeregan','-',21,'optional','Gnomeregan path lower hall east',1,-471.5,446.5,-230.6,'path anchor: lower hall east'),
(14,90,0,'Gnomeregan','-',22,'optional','Gnomeregan path lower hall north',1,-465.6,512.2,-230.6,'path anchor: lower hall north'),
(14,90,0,'Gnomeregan','-',23,'optional','Gnomeregan path lower hall corner',1,-531.5,587.7,-230.6,'path anchor: north corner of the lower hall; the ramp up to Electrocutioner 6000 starts here'),
(14,90,0,'Gnomeregan','-',24,'boss','Electrocutioner 6000',6235,-552,502.9,-216.7,'drops the Workshop Key; the Workshop Door it opens is not on the way to the later bosses'),
(14,90,0,'Gnomeregan','-',25,'optional','Gnomeregan path lower hall far west',1,-576,588,-230,'path anchor: on the floor of the lower hall west of the ramp; the way to the next boss leaves the hall here'),
(14,90,0,'Gnomeregan','-',26,'optional','Gnomeregan path long hall',1,-634,500,-230,'path anchor: the long hall west of Electrocutioner 6000 (it runs south)'),
(14,90,0,'Gnomeregan','-',27,'optional','Gnomeregan path long hall south',1,-641,423,-230,'path anchor: south end of the long hall'),
(14,90,0,'Gnomeregan','-',28,'optional','Gnomeregan path ramp down',1,-628,366,-250,'path anchor: ramp down to the lowest level'),
(14,90,0,'Gnomeregan','-',29,'optional','Gnomeregan path lowest level',1,-686,405,-273,'path anchor: bottom of the ramp'),
(14,90,0,'Gnomeregan','-',30,'optional','Gnomeregan path workshop west',1,-757,418,-272,'path anchor: the passage west towards Crowd Pummeler 9-60'),
(14,90,0,'Gnomeregan','-',31,'optional','Gnomeregan path workshop far',1,-848,430,-272,'path anchor: end of the passage; Crowd Pummeler 9-60 stands 70 yd south'),
(14,90,0,'Gnomeregan','-',32,'boss','Crowd Pummeler 9-60',6229,-889.1,360.7,-272.5,'dead end west of the lowest level; the way there has no door'),
(14,90,0,'Gnomeregan','-',33,'optional','Gnomeregan path way back west',1,-820,431,-272,'path anchor: the way back from Crowd Pummeler 9-60 east along the passage'),
(14,90,0,'Gnomeregan','-',34,'optional','Gnomeregan path way back middle',1,-727,442,-273,'path anchor: the passage back to the lowest level'),
(14,90,0,'Gnomeregan','-',35,'optional','Gnomeregan path way back east',1,-643,454,-273,'path anchor: east end of the passage'),
(14,90,0,'Gnomeregan','-',36,'optional','Gnomeregan path way back hall',1,-628,521,-273,'path anchor: lowest level under the long hall; the way down to Thermaplugg starts here'),
(14,90,0,'Gnomeregan','-',37,'optional','Gnomeregan path way down',1,-686,541,-289,'path anchor: top of the spiral ramps to the final chamber'),
(14,90,0,'Gnomeregan','-',38,'optional','Gnomeregan path spiral 1',1,-754,580,-304,'path anchor: lower spiral ramp (first turn) (a second ramp winds above it to the Dark Iron Ambassador)'),
(14,90,0,'Gnomeregan','-',39,'optional','Gnomeregan path spiral 2',1,-741,632,-316,'path anchor: lower spiral ramp (second turn)'),
(14,90,0,'Gnomeregan','-',40,'optional','Gnomeregan path spiral 3',1,-724,690,-331,'path anchor: foot of the spiral ramps'),
(14,90,0,'Gnomeregan','-',41,'optional','Gnomeregan path final passage',1,-663,695,-332,'path anchor: passage east to the door of the final chamber'),
(14,90,0,'Gnomeregan','-',42,'optional','Dark Iron Ambassador',6228,-718.1,565.2,-289.1,'rare (present in 15 percent of the runs); top of the upper spiral ramp north of the foot of the ramps; the walk is left out when he is not there'),
(14,90,0,'Gnomeregan','-',43,'door','The Final Chamber',142207,-618.608,691.118,-327.049,'no script opens it; the leader opens it by hand before the walk goes through'),
(14,90,0,'Gnomeregan','-',44,'boss','Mekgineer Thermaplugg',7800,-531.3,670.2,-325.2,'buttons must be pressed during fight (scripted): six Buttons around the room each stop one Gnome Face that sends Walking Bombs; the module has no button mechanism and does not press them');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id`=14 AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 44;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
