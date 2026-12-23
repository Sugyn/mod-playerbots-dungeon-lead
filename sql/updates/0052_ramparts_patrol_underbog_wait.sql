-- The heroic Hellfire Ramparts wait for the patrol before the third pack; the heroic Underbog waits nearer to the way of the second Underbat patrol
-- Replaces the Underbog and Hellfire Ramparts routes.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
-- Underbog
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(186,546,1,'Underbog','-',1,'optional','Underbat',17724,50.7,-44.2,-2.7,'single Underbat on the way to Hungarfen; usually joined by 1 more unit'),
(186,546,1,'Underbog','-',2,'optional','Underbog Lurker',17725,44.2,-106.9,-3.2,'pack of 3 (2 Lurker + Shambler) on the way to Hungarfen'),
(186,546,1,'Underbog','-',3,'optional','Underbog Lurker',17725,49.4,-164.0,-2.8,'pack of 3 (Lurker + Shambler + Underbat) on the way to Hungarfen; pulled back over the slope; stand=48/-137/-2'),
(186,546,1,'Underbog','-',4,'optional','Underbat',17724,45,-180,-3.5,'three Underbats that patrol from here to the north passage: the party waits for them on cleared ground; stand=44/-172/-3'),
(186,546,1,'Underbog','-',5,'optional','Underbat',17724,33.9,-229.5,-4.5,'two Underbats that patrol the east side: the party waits for them on cleared ground; stand=40/-177/-3.6'),
(186,546,1,'Underbog','-',6,'optional','Underbog Lurker',17725,6.1,-176.6,-4.5,'pack of 3 (two Lurkers and an Underbat); stand=33/-180/-4'),
(186,546,1,'Underbog','-',7,'optional','Bog Giant',17723,10.5,-208.1,-4.5,'single Giant in the middle of the hall; pulled away from the groups around him; stand=28/-188/-4'),
(186,546,1,'Underbog','-',8,'optional','Underbog Lurker',17725,-18,-205.5,-4.5,'pack of 3 (two Underbats and a Lurker); stand=8/-199/-4.5'),
(186,546,1,'Underbog','-',9,'optional','Underbog Lurker',17725,-16,-237.3,-4.5,'pack of 3 (two Underbats and a Lurker); stand=-3/-213/-4.5'),
(186,546,1,'Underbog','-',10,'optional','Underbog Lurker',17725,-51.9,-246.6,-4.5,'pack of 3 (2 Lurker + Shambler) on the way to Hungarfen; stand=-26/-237/-4.5'),
(186,546,1,'Underbog','-',11,'optional','Bog Giant',17723,-97.9,-348.8,33.0,'pair of 2 (2 Giant) in front of Hungarfen; they stand 33 yd apart and come together (formation) - pulled from the north so that Hungarfen 38 yd from the nearer Giant stays out of the fight'),
(186,546,1,'Underbog','-',12,'boss','Hungarfen',17770,-121.3,-388.6,36.9,''),
(186,546,1,'Underbog','-',13,'optional','Bog Giant',17723,5.8,-382.8,27.1,'single Giant on the way to Ghaz\'an; usually joined by 4 more units'),
(186,546,1,'Underbog','-',14,'optional','Bog Giant',17723,77.6,-384.6,33.3,'single Giant on the way to Ghaz\'an'),
(186,546,1,'Underbog','-',15,'optional','Wrathfin Sentry',17727,148.1,-424.8,48.6,'pack of 2 (2 Sentry) on the way to Ghaz\'an'),
(186,546,1,'Underbog','-',16,'optional','Murkblood Tribesman',17728,177.1,-412.5,48.3,'pack of 3 (Healer + Oracle + Tribesman) on the way to Ghaz\'an'),
(186,546,1,'Underbog','-',17,'optional','Murkblood Tribesman',17728,182.3,-390.6,48.2,'pack of 3 (2 Tribesman + Oracle) on the way to Ghaz\'an'),
(186,546,1,'Underbog','-',18,'optional','Wrathfin Warrior',17735,256.6,-374.5,72.3,'pack of 4 (2 Tribesman + Healer + Warrior) on the way to Ghaz\'an'),
(186,546,1,'Underbog','-',19,'optional','Murkblood Tribesman',17728,202.3,-389.2,72.5,'pack of 3 (Healer + Oracle + Tribesman) on the way to Ghaz\'an'),
(186,546,1,'Underbog','-',20,'optional','Wrathfin Warrior',17735,163.9,-429.2,72.4,'pack of 4 (2 Oracle + Tribesman + Warrior) on the way to Ghaz\'an'),
(186,546,1,'Underbog','-',21,'boss','Ghaz\'an',18105,193.7,-425,43.5,''),
(186,546,1,'Underbog','-',22,'optional','Ghaz\'an platform exit (bridge)',1,213.3,-375.2,50.5,'path bridge: the way from the platform where Ghaz\'an dies to Swamplord leads back by the terrace and the swamp to the land way; the leader walks it only from the platform (near=233/-464/81/70; entry=1 waypoint template that never spawns)'),
(186,546,1,'Underbog','-',23,'optional','Hungarfen road (bridge)',1,-98.4,-305.6,26.8,'path bridge: second leg of the way back from the platform of Ghaz\'an (near=213.3/-375.2/50.5/60; entry=1 waypoint template that never spawns)'),
(186,546,1,'Underbog','-',24,'optional','Swamplord approach (bridge)',1,220.1,-147.8,-0.4,'path bridge: the land way ends here (the navmesh ends) and the walk to Swamplord goes on up the ramp; a path query to Swamplord alone is partial and from the platform ends in the pond (entry=1 waypoint template that never spawns)'),
(186,546,1,'Underbog','-',25,'boss','Swamplord Musel\'ek',17826,288.6,-121.8,29.7,'with Claw'),
(186,546,1,'Underbog','-',26,'boss','The Black Stalker',17882,143.4,9.1,27.6,'');

-- Hellfire Ramparts
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(188,543,1,'Hellfire Ramparts','-',1,'optional','Bonechewer Hungerer',17259,-1329.6,1667.1,68.7,'pack of 2 (2 Hungerer) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',2,'optional','Bonechewer Hungerer',17259,-1286.7,1669.9,68.9,'pack of 2 (2 Hungerer) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',3,'optional','Bonechewer Ravener',17264,-1273.4,1668.0,68.7,'Ravener with two Warhounds that patrol past the next two packs: the party waits for them on cleared ground; stand=-1290/1674/68.6'),
(188,543,1,'Hellfire Ramparts','-',4,'optional','Bonechewer Destroyer',17271,-1269.6,1654.0,69.1,'pack of 3 (2 Darkcaster + Destroyer) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',5,'optional','Bonechewer Destroyer',17271,-1245.0,1646.4,67.8,'pack of 3 (2 Archer + Destroyer) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',6,'optional','Bonechewer Destroyer',17271,-1242.7,1616.5,68.6,'pack of 3 (Archer + Darkcaster + Destroyer) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',7,'optional','Shattered Hand Warhound',17280,-1254.8,1590.8,68.6,'pack of 4 (2 Hungerer + 2 Warhound) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',8,'optional','Bonechewer Ripper',17281,-1265.8,1562.3,68.7,'pack of 4 (3 Scryer + Ripper) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',9,'optional','Bonechewer Destroyer',17271,-1276.8,1537.1,68.6,'pack of 3 (2 Destroyer + Beastmaster) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',10,'optional','Shattered Hand Warhound',17280,-1223.5,1468.3,68.6,'pack of 4 (2 Hungerer + 2 Warhound) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',11,'optional','Bonechewer Destroyer',17271,-1184.1,1485.2,68.5,'pack of 3 (2 Darkcaster + Destroyer) on the way to Gargolmar; usually joined by 1 more unit'),
(188,543,1,'Hellfire Ramparts','-',12,'boss','Watchkeeper Gargolmar',17306,-1187.2,1530.5,68.5,''),
(188,543,1,'Hellfire Ramparts','-',13,'optional','Bonechewer Hungerer',17259,-1207.7,1533.9,68.6,'pack of 2 (2 Hungerer) on the way to Vazruden'),
(188,543,1,'Hellfire Ramparts','-',14,'optional','Bonechewer Ripper',17281,-1240.2,1565.0,91.2,'pack of 5 (4 Scryer + Ripper) on the way to Vazruden; linked in one spawn group and cannot be split'),
(188,543,1,'Hellfire Ramparts','-',15,'optional','Bonechewer Destroyer',17271,-1259.3,1597.8,92.1,'pack of 2 (2 Destroyer) on the way to Vazruden'),
(188,543,1,'Hellfire Ramparts','-',16,'optional','Bleeding Hollow Archer',17270,-1270.9,1627.8,91.8,'pack of 3 (2 Archer + Destroyer) on the way to Vazruden; usually joined by 1 more unit'),
(188,543,1,'Hellfire Ramparts','-',17,'optional','Bonechewer Destroyer',17271,-1314.6,1616.0,91.7,'pack of 3 (2 Archer + Destroyer) on the way to Vazruden'),
(188,543,1,'Hellfire Ramparts','-',18,'boss','Vazruden the Herald',17307,-1378.5,1698.2,104.1,'Nazan lands after Vazruden dismounts (script)'),
(188,543,1,'Hellfire Ramparts','-',19,'optional','Bleeding Hollow Darkcaster',17269,-1162.4,1688.9,91.8,'pack of 2 (2 Darkcaster) on the way to Omor'),
(188,543,1,'Hellfire Ramparts','-',20,'boss','Omor the Unscarred',17308,-1122.3,1718.4,89.4,'');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id` IN (186,188) AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 46;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
