-- Shadowfang Keep and Zul'Farrak: a door row names the creatures whose talk opens it (`opener=<entry>` in the
-- note), so a talk step whose NPC is gone can be settled by the door being open.
-- Replaces the Shadowfang Keep and Zul'Farrak routes.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(8,33,0,'Shadowfang Keep','-',1,'boss','Rethilgore',3914,-252.1,2123.1,81.2,''),
(8,33,0,'Shadowfang Keep','-',2,'talk','Deathstalker Adamant',3849,-243.712,2113.72,81.2629,'Horde prisoner: \'Please unlock the courtyard door\' after Rethilgore'),
(8,33,0,'Shadowfang Keep','-',3,'talk','Sorcerer Ashcrombe',3850,-240.904,2122.55,81.2629,'Alliance prisoner: \'Please unlock the courtyard door\' after Rethilgore'),
(8,33,0,'Shadowfang Keep','-',4,'door','Courtyard door',18895,-242.581,2159.05,90.6226,'opened by Deathstalker Adamant / Sorcerer Ashcrombe after Rethilgore (opener=3849/3850)'),
(8,33,0,'Shadowfang Keep','-',5,'optional','Slavering Worg',3862,-231.9,2165.9,79.8,'courtyard: worg by the door - the courtyard packs are pulled one by one - not crossed'),
(8,33,0,'Shadowfang Keep','-',6,'optional','Shadowfang Moonwalker',3853,-223.4,2202.7,79.8,'courtyard: pair west of the fountain'),
(8,33,0,'Shadowfang Keep','-',7,'optional','Slavering Worg',3862,-204,2184.1,79.8,'courtyard: worg + moonwalkers east'),
(8,33,0,'Shadowfang Keep','-',8,'optional','Haunted Servitor',3875,-205.2,2208.9,79.8,'courtyard: servitor + worg patrol at the fountain'),
(8,33,0,'Shadowfang Keep','-',9,'optional','Shadowfang Moonwalker',3853,-217.1,2225.2,79.8,'courtyard: north of the fountain'),
(8,33,0,'Shadowfang Keep','-',10,'optional','Shadowfang Moonwalker',3853,-199.1,2221,79.8,'courtyard: moonwalker + worg north-east'),
(8,33,0,'Shadowfang Keep','-',11,'optional','Fel Steed',3864,-223.6,2245.7,79.9,'courtyard: fel steeds + moonwalker below Razorclaw'),
(8,33,0,'Shadowfang Keep','-',12,'boss','Razorclaw the Butcher',3886,-202.6,2258,76.3,''),
(8,33,0,'Shadowfang Keep','-',13,'boss','Baron Silverlaine',3887,-275.3,2297.4,76.2,''),
(8,33,0,'Shadowfang Keep','-',14,'boss','Commander Springvale',4278,-222.6,2259.4,102.8,''),
(8,33,0,'Shadowfang Keep','-',15,'boss','Odo the Blindwatcher',4279,-236.7,2146.1,100.1,''),
(8,33,0,'Shadowfang Keep','-',16,'boss','Fenrus the Devourer',4274,-135.6,2168.7,128.8,''),
(8,33,0,'Shadowfang Keep','-',17,'boss','Wolf Master Nandos',3927,-120.7,2162,155.8,'kills opens Arugal\'s door'),
(8,33,0,'Shadowfang Keep','-',18,'boss','Archmage Arugal',4275,-76.8,2152.4,155.8,'');
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(24,209,0,'Zul\'Farrak','-',1,'boss','Theka the Martyr',7272,1778,859.7,8.9,''),
(24,209,0,'Zul\'Farrak','-',2,'boss','Antu\'sul',8127,1815.8,670.4,15,''),
(24,209,0,'Zul\'Farrak','-',3,'boss','Witch Doctor Zum\'rah',7271,1912.2,1016.1,11.6,''),
(24,209,0,'Zul\'Farrak','-',4,'boss','Sandfury Executioner',7274,1886.8,1289.9,46,'pyramid top, drops Executioner\'s Key'),
(24,209,0,'Zul\'Farrak','-',5,'use','Troll Cage',141070,1890.96,1294.47,48.1535,'opened with Executioner\'s Key - the waves come up the stairs at once'),
(24,209,0,'Zul\'Farrak','-',6,'talk','Weegli Blastfuse',7607,1881.05,1297.36,48.419,'once the crew is downstairs: he blows the End Door - first, or he turns hostile with Bly'),
(24,209,0,'Zul\'Farrak','-',7,'talk','Sergeant Bly',7604,1882.89,1299.27,48.3843,'after Weegli: Bly and his crew turn hostile'),
(24,209,0,'Zul\'Farrak','-',8,'required','Sergeant Bly',7604,1883.82,1200.83,8.87,'fought where the crew waits downstairs'),
(24,209,0,'Zul\'Farrak','-',9,'event','Nekrum Gutchewer',7796,NULL,NULL,NULL,'wave 3'),
(24,209,0,'Zul\'Farrak','-',10,'event','Shadowpriest Sezz\'ziz',7275,NULL,NULL,NULL,'wave 3'),
(24,209,0,'Zul\'Farrak','-',11,'door','End Door',146084,1854.53,1142.89,16.0846,'blown by Weegli (opener=7607); Ukorz is behind it'),
(24,209,0,'Zul\'Farrak','-',12,'boss','Chief Ukorz Sandscalp',7267,1727.5,1017.3,54.9,'with Ruuzlu'),
(24,209,0,'Zul\'Farrak','-',13,'optional','Hydromancer Velratha',7795,1698.2,1210.7,9.4,''),
(24,209,0,'Zul\'Farrak','-',14,'optional','Gahz\'rilla',NULL,NULL,NULL,NULL,'Mallet summon');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id` IN (8,24) AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 32;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
