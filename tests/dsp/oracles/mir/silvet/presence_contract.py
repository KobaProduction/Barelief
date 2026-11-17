"""Exact consistency of actual per-call feature-map observations."""
from reference_parity import CaptureError,record_from_json

def require(condition,message):
    if not condition:raise CaptureError(message)

def ragged_rows(record,root):
    values,offsets=record_from_json(record).load(root)
    return [values[int(begin):int(end)].tolist() for begin,end in zip(offsets[:-1],offsets[1:])]

def validate_presence(outputs,root):
    def load(name):return record_from_json(outputs[name]).load(root)
    count=int(load('processCalls'));calls=load('featureCalls').tolist()
    require(calls==[*range(count),-1],'Presence capture lacks exact ordered process/EOF calls')
    keys=ragged_rows(outputs['featureGroups'],root);sizes=ragged_rows(outputs['featureGroupSizes'],root)
    require(len(keys)==len(sizes)==len(calls),'Presence group rows/calls differ')
    groups=len(load('outputIdentifiers'))
    for ids,lengths in zip(keys,sizes):
        require(ids==sorted(set(ids)) and len(ids)==len(lengths),'Map keys/order/group sizes invalid')
        require(all(0<=key<groups for key in ids) and all(size>=0 for size in lengths),'Undeclared group or negative event count')
    for group in range(groups):validate_group(outputs,root,group,calls,keys,sizes)

def validate_group(outputs,root,group,calls,keys,sizes):
    prefix='output'+str(group)+'_'
    def load(name):return record_from_json(outputs[prefix+name]).load(root)
    require(load('observedCall').tolist()==calls,'Group observation omitted a call')
    present=[int(group in row) for row in keys]
    require(load('present').tolist()==present,'Absent/present-empty membership inconsistent with actual keys')
    expected=[]
    for call,ids,lengths in zip(calls,keys,sizes):
        if group in ids:expected.extend([call]*lengths[ids.index(group)])
    actual=load('call').tolist();require(actual==expected,'Event row count/order differs from actual map group size')
    require(len(ragged_rows(outputs[prefix+'values'],root))==len(actual),'Event payload rows disagree')
    for name in ['labels','hasTime','sec','nsec','hasDuration','durationSec','durationNsec']:
        require(len(load(name))==len(actual),'Event field row count differs: '+name)
