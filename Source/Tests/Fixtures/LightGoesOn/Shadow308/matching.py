"""D5 std430 light-to-author matching. Spot.direction is the receiver-to-light axis."""
def match_lights(expected,lights):
    results=[]
    for src in expected:
        matches=[]
        for row in lights['lights']:
            if row['type']!=src['type']:continue
            if sum((x-y)**2 for x,y in zip(row['position'],src['position']))>.002**2:continue
            if row['type']=='spot' and sum(x*y for x,y in zip(row['direction'],src['toLight']))<.999:continue
            matches.append(row)
        result=dict(name=src['name'],entity=src['entity'],component=src['component'],expected=src,candidates=matches)
        if len(matches)==1:
            light=matches[0]
            result.update(radiusMatches=abs(light['radius']-src['settings']['radius'])<.001,
                          intensityMatches=abs(light['intensity']-src['settings']['intensity'])<.001)
            if light.get('validAtlasOwner'):
                first=light['firstView'];result['views']=lights['views'][first:first+light['viewCount']]
        results.append(result)
    return results
