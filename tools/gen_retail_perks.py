# Copyright (C) 2026 Peter Dowdy
# This file is part of FreeFT. See license.txt for details.

# Generates FreeFT data/perks.xml from the retail BOS.exe perk table (@0x4a4500) and locale text.
# Usage: python3 tools/gen_retail_perks.py <BOS.exe> <bos_unpacked/locale/game> data/perks.xml
import struct,sys,re,html
exe,locdir,out=sys.argv[1:4]
d=open(exe,'rb').read()
pe=struct.unpack_from('<I',d,0x3c)[0]
nsec=struct.unpack_from('<H',d,pe+6)[0]; opt=struct.unpack_from('<H',d,pe+20)[0]
base=struct.unpack_from('<I',d,pe+24+28)[0]
secs=[struct.unpack_from('<8sIIII',d,pe+24+opt+i*40)[1:] for i in range(nsec)]
def s(p):
    if p==0: return ''
    r=p-base
    for vs,va,rs,ra in secs:
        if va<=r<va+max(vs,rs):
            f=r-va+ra; return d[f:d.index(b'\0',f)].decode('latin1')
    return ''
def loc(fn):
    t={}
    for line in open(locdir+'/'+fn,encoding='latin1'):
        line=line.strip()
        if line.startswith('//'): continue
        m=re.match(r'(\w+)\s*=\s*\{(.*?)\}',line)
        if m: t[m.group(1)]=m.group(2).strip()
    return t
P=loc('perk.txt'); T=loc('trait.txt')
# FreeFT keeps its established spellings for perks referenced by game code
rename={'bendTheRules':'Bend the Rules','breakTheRules':'Break the Rules','hitTheDeck':'Hit the Deck!',
 'talonOfFear':'Talon of Fear','hideOfScars':'Hide of Scars','wayOfTheFruit':'Way of the Fruit',
 'divineFavour':'Divine Favor','stat':'Stat!','boneHead':'Bonehead'}
def snake(x): return re.sub(r'([A-Z])',lambda m:'_'+m.group(1).lower(),x).replace('heaven','heav')
skills=['smallGuns','bigGuns','energyWeapons','unarmed','meleeWeapons','throwing','firstAid','doctor','sneak',
 'lockpick','steal','traps','science','repair','pilot','barter','gambling','outdoorsman']
def a(x): return html.escape(str(x),quote=True)
lines=['<?xml version="1.0" encoding="utf-8"?>',
'<!-- Generated from the retail Fallout Tactics 1.27 BOS.exe perk table (@file 0x4a4500, 0x4C-byte records)',
'     and locale/game/perk.txt, trait.txt.',
'     ranks="-1": retail never offers the perk. special = S P E C I A L requirement: N>0 at least N,',
'     N<0 must be under |N|, -1000 below racial maximum. skill_op: 1 = OR, 2 = AND.',
'     exclude_races / only_race: retail race names (substring match). -->',
'<perks_db>','\t<perks>']
for i in range(111):
    r=struct.unpack_from('<19i',d,0x4a4500+i*76)
    rid=s(r[0])
    if not rid: continue
    name=rename.get(rid, P.get('name_'+rid, rid))
    desc=P.get('desc_'+rid,'')
    sk1=s(r[5]); sk2=s(r[8])
    for sk in (sk1,sk2): assert sk=='' or sk in skills, sk
    pid=re.sub(r'[^a-z0-9]+','_',name.lower()).strip('_')
    attrs=[('id',pid),('name',name),('retail_index',i),('ranks',r[1]),('min_level',r[2]),
        ('special',' '.join(str(x) for x in r[10:17]))]
    if sk1: attrs+= [('skill1',sk1),('skill1_val',r[6])]
    if sk2: attrs+= [('skill_op',r[7]),('skill2',sk2),('skill2_val',r[9])]
    if s(r[3]): attrs+= [('effect_stat',s(r[3])),('effect_amount',r[4])]
    if s(r[17]): attrs.append(('exclude_races',s(r[17])))
    if s(r[18]): attrs.append(('only_race',s(r[18])))
    attrs.append(('desc',desc))
    lines.append('\t\t<perk '+' '.join('%s="%s"'%(k,a(v)) for k,v in attrs)+' />')
lines.append('\t</perks>')
lines.append('\t<!-- 16 optional + 11 racial traits; races from Manual p.56-57 -->')
lines.append('\t<traits>')
traits=[('fastMetabolism','Fast Metabolism','human,mutant,deathclaw'),
 ('bruiser','Bruiser','human,mutant,deathclaw,robot'),
 ('smallFrame','Small Frame','human,ghoul,deathclaw,robot'),
 ('oneHander','One Hander','human,ghoul,mutant,deathclaw,robot'),
 ('finesse','Finesse','human,ghoul,deathclaw,robot'),
 ('kamikaze','Kamikaze','all'),
 ('heavyHanded','Heavy Handed','human,mutant,deathclaw,robot'),
 ('fastShot','Fast Shot','human,ghoul,mutant,robot'),
 ('bloodyMess','Bloody Mess','all'),
 ('jinxed','Jinxed','all'),
 ('goodNatured','Good Natured','human,ghoul,mutant'),
 ('chemReliant','Chem Reliant','human,ghoul,mutant,deathclaw'),
 ('chemResistant','Chem Resistant','human,ghoul,mutant,deathclaw'),
 ('nightPerson','Night Person','human,ghoul,mutant,deathclaw'),
 ('skilled','Skilled','human,ghoul,mutant,deathclaw'),
 ('gifted','Gifted','human,ghoul,mutant,deathclaw'),
 ('glowingOne','Glowing One','ghoul'),('techWizard','Tech Wizard','ghoul'),('fearTheReaper','Fear the Reaper','ghoul'),
 ('vatSkin','Vat Skin','mutant'),('hamFisted','Ham Fisted','mutant'),
 ('domesticated','Domesticated','deathclaw'),('rabid','Rabid','deathclaw'),
 ('tightNuts','Tight Nuts','robot'),('targetingComputer','Targeting Computer','robot'),
 ('empShielding','EMP Shielding','robot'),('betaSoftware','Beta Software','robot')]
for rid,name,races in traits:
    tid=re.sub(r'[^a-z0-9]+','_',name.lower()).strip('_')
    lines.append('\t\t<trait id="%s" name="%s" races="%s" racial="%d" desc="%s" />'%(tid,a(name),races,
        1 if ',' not in races and races!='all' else 0, a(T.get('desc_'+rid,''))))
lines+=['\t</traits>','</perks_db>','']
open(out,'w').write('\n'.join(lines))
