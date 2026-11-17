"""Vamp multi-authority adapter on accepted F artifact/typed/native proof guards.

There is intentionally no path-only verification cache. Every comparison checks
the expected sealed digest and its complete command again, even after a control.
"""
from pathlib import Path
import re
from reference_parity import CaptureError,digest,read_json,record_from_json
from mir_originals._artifact_proof import resolve_source_artifact
from mir_originals._commands import verify_exact_argv
from mir_originals._contracts import config_digest

PINS={'silvet':('cannam/silvet','830d348f8571749745040af1325409932fd25cb1'),
      'nnls_chroma':('c4dm/nnls-chroma','4c5f214a75cb354f8d8c933e161377c5b4d83713')}
SDK=('vamp-plugins/vamp-plugin-sdk','67adfc2bf9486912a0fce5123cf54360ea2678bc')
BOOST=('boostorg/boost','65c1319bb92fe7a9a4abd588eff5818d9c2bccf9')
IDS={'silvet':['notes','onsets','onoffsets','timefreq','pitchactivation','chroma','templates'],
     'nnls_chroma':['logfreqspec','tunedlogfreqspec','semitonespectrum','chroma','basschroma','bothchroma'],
     'chordino':['simplechord','chordnotes','harmonicchange','loglikelihood'],
     'tuning':['tuning','localtuning']}

def require(condition,message):
    if not condition:raise CaptureError(message)

def artifact(row,source=False):
    expected=row['sha256'];path=Path(row['path']).resolve()
    require(bool(re.fullmatch('[0-9a-f]{64}',expected)),'Invalid expected artifact digest')
    if source:return resolve_source_artifact(path,expected)
    require(digest(path)==expected,'Artifact digest changed: '+str(path))
    return {'path':str(path),'sha256':expected}

def successful(execution,compiler=None,legacy_build=False):
    require(type(execution.get('returncode')) is int and execution['returncode']==0,'Execution unsuccessful')
    require(execution.get('timed_out',False) is False,'Execution timed out')
    if not legacy_build:require('timed_out' in execution,'Runtime timeout evidence absent')
    if compiler is not None:
        require(execution['argv'][0]==compiler['path'],'Build invoked unrelated compiler')
        if 'binary_sha256' in execution:require(execution['binary_sha256']==compiler['sha256'],'Build compiler digest mismatch')

def source_authorities(build,library,transaction):
    expected_authorities={'plugin':PINS[library],'sdk':SDK}
    if library=='nnls_chroma':expected_authorities['boost']=BOOST
    require(set(build['source_authorities'])==set(expected_authorities),'Unexpected source authority set')
    pins={}
    for name,expected in expected_authorities.items():
        authority=build['source_authorities'][name];artifact(authority);path=Path(authority['path'])
        pin=read_json(path)
        require((pin['repository'],pin['revision'])==expected,'Source library/revision mismatch')
        require(authority['revision']==expected[1],'Build authority revision mismatch')
        if name=='boost':
            require(pin['version']=='1.86.0','Original Boost version mismatch')
            artifact(pin['archive'])
        identity=(str(path.resolve()),authority['sha256'],*expected)
        if identity in transaction:
            pins[path.parent.resolve()]=pin;continue
        for member,row in pin['files'].items():
            target=(path.parent/member).resolve()
            require(target.is_relative_to(path.parent.resolve()),'Source member escaped authority')
            require(digest(target)==row['sha256'],'Source dependency changed: '+member)
        transaction.add(identity)
        pins[path.parent.resolve()]=pin
    return pins

def compilation_source(path,expected,pins,observer):
    path=Path(path).resolve()
    if path==Path(observer['path']).resolve():
        require(expected==observer['sha256'],'Observer compilation hash mismatch');return
    matches=[pin['files'].get(path.relative_to(root).as_posix()) for root,pin in pins.items() if path.is_relative_to(root)]
    require(len(matches)==1 and matches[0] and matches[0]['sha256']==expected,'Compiled source not in pinned authority')
    require(digest(path)==expected,'Compiled original source changed')

def compile_command(command,build,pins):
    execution=command.get('execution',command);successful(execution,build['compiler'],True)
    argv=execution['argv'];obj=command['object'];artifact(obj)
    compiled=argv[argv.index('-o')+1]
    if compiled!=obj['path']:
        require('reused_from' in command,'Compile output/object binding mismatch')
        artifact({'path':compiled,'sha256':obj['sha256']})
        artifact({'path':command['reused_from'],'sha256':obj['sha256']})
    compilation_source(argv[argv.index('-c')+1],command['source_sha256'],pins,build['observer'])
    return obj['path']

def linked_objects(link,objects,build):
    successful(link,build['compiler'],True);argv=link['argv']
    require(argv[argv.index('-o')+1]==build['binary']['path'],'Link executable binding mismatch')
    actual=[arg for arg in argv[1:argv.index('-o')] if arg.endswith(('.o','.obj'))]
    require(actual==objects,'Link object order/identity mismatch')

def verify_build(reference,library,_transaction=None):
    # Fresh per public boundary; parent builds only share identical immutable authority bytes.
    transaction=set() if _transaction is None else _transaction
    artifact(reference);build=read_json(Path(reference['path']))
    require(build.get('complete') is True and build['library']==library,'Incomplete or wrong-library original build')
    require(build['format'] in {'mir-vamp-original-build-v1','mir-e-additive-original-build-v1'},'Unknown original build schema')
    pins=source_authorities(build,library,transaction)
    for key in ('compiler','binary'):artifact(build[key])
    artifact(build['observer'],True)
    for path,expected in build['observer']['helpers'].items():artifact({'path':path,'sha256':expected},True)
    objects=[];links=[]
    parent=None
    if 'F_parent_build' in build:parent=verify_build(build['F_parent_build'],library,transaction)
    parent_objects={} if parent is None else {row.get('object',row.get('reused_object'))['path']:row for row in parent['commands'] if 'object' in row or 'reused_object' in row}
    for command in build['commands']:
        if 'reused_object' in command:
            row=command['reused_object'];artifact(row);original=parent_objects.get(row['path'])
            require(original is not None and original.get('object',original.get('reused_object'))==row,'Reused object not in verified parent build')
            require(original['source_sha256']==command['source_sha256'],'Reused source identity differs')
            previous=original.get('source')
            if previous is None:
                args=original.get('execution',original)['argv'];previous=args[args.index('-c')+1]
            require(previous==command['source'],'Reused object source path mismatch')
            objects.append(row['path'])
        elif 'object' in command:objects.append(compile_command(command,build,pins))
        else:links.append(command)
    if 'link' in build:links.append(build['link'])
    require(len(links)==1 and len(objects)>0,'Complete build needs one ordered link')
    linked_objects(links[0],objects,build)
    return build

def settings_arguments(settings,library):
    variant=settings['variant'];require(variant in {'live','hq','nnls_chroma','chordino','tuning'},'Unknown source variant')
    require((library=='silvet')==(variant in ('live','hq')),'Variant/library mismatch')
    extra=settings.get('observer_extra_arguments',[])
    if extra:
        require(len(extra)>=4,'Incomplete lifecycle options')
        for index,key in enumerate(('step','start_sec','start_nsec','reset_before_call')):
            require(int(extra[index])==settings[key],'Source option/config mismatch: '+key)
        parameters=dict(value.split('=',1) for value in extra[4:])
        require(len(parameters)==len(extra)-4,'Duplicate source parameter option')
        require({key:float(value) for key,value in parameters.items()}==settings['source_parameters'],'Source parameter/config mismatch')
    return list(extra)

def expected_command(binary,original,root,prefix):
    settings=original['settings'];extra=settings_arguments(settings,original['library'])
    pcm=(root/original['inputs']['pcm']['path']).resolve()
    return [str(Path(binary).resolve()),settings['variant'],str(settings['sampleRate']),str(settings['host_block']),str(pcm),str((root/prefix).resolve()),*extra]

def leaf_paths(value):
    if isinstance(value,dict):
        if 'path' in value and 'sha256' in value:yield value['path']
        for child in value.values():yield from leaf_paths(child)
    elif isinstance(value,list):
        for child in value:yield from leaf_paths(child)

def load_records(records,root,prefix=None):
    for name,row in records.items():
        for leaf in leaf_paths(row):
            path=(root/leaf).resolve()
            require(path.is_relative_to(root.resolve()),'Capture artifact path escaped')
            if prefix is not None:require(Path(leaf).name.startswith(prefix+'.'),'Output artifact prefix mismatch')
        record_from_json(row).load(root)

def expected_fields(original,presence):
    variant=original['settings']['variant'];ids=IDS['silvet' if variant in ('live','hq') else variant]
    fields={'outputIdentifiers','outputUnits','outputSampleRates','outputSampleTypes','processCalls','step','block'}
    suffixes=['values','labels','call','hasTime','sec','nsec','hasDuration','durationSec','durationNsec']
    if presence:suffixes+=['observedCall','present'];fields|={'featureCalls','featureGroups','featureGroupSizes'}
    return fields|{'output'+str(i)+'_'+suffix for i in range(len(ids)) for suffix in suffixes}

def validate_outputs(original,root,presence):
    require(set(original['outputs'])==expected_fields(original,presence),'Incomplete/unknown source output contract')
    load_records(original['inputs'],root);load_records(original['outputs'],root,'original')
    def load(name):return record_from_json(original['outputs'][name]).load(root)
    variant=original['settings']['variant'];ids=IDS['silvet' if variant in ('live','hq') else variant]
    require(load('outputIdentifiers')==ids,'Source output identifiers/order mismatch')
    step=int(load('step'));block=int(load('block'));pcm=record_from_json(original['inputs']['pcm']).load(root)
    require(block==original['settings']['host_block'],'Source block metadata mismatch')
    expected_step=original['settings'].get('step',block if original['library']=='silvet' else 2048)
    require(step==expected_step and step>0,'Source hop metadata mismatch')
    require(int(load('processCalls'))==(len(pcm)+step-1)//step,'Source process/input call count mismatch')

def verify_original(original,_digest=None,*,context):
    successful(original['execution'])
    require(original.get('status')=='ORIGINAL_OUTPUTS','Original unavailable/failed status')
    library=context['library'];require(original['library']==library,'Original expected library mismatch')
    build=verify_build(original['build_proof'],library)
    execution=original['execution'];binary=build['binary']
    require(execution['binary_sha256']==binary['sha256'],'Original execution/build binary digest mismatch')
    path=Path(context['path']).resolve()
    require(execution['argv']==expected_command(binary['path'],original,path.parent,'original'),'Original complete command/config/input/prefix binding mismatch')
    summary_path=Path(context['summary_path']);require(digest(summary_path)==context['summary_sha256'],'Original summary changed')
    summary=read_json(summary_path);require(summary['library']==library,'Summary library mismatch')
    rows=[row for row in summary['cases'] if Path(row['path']).resolve()==path]
    require(len(rows)==1 and rows[0]['sha256']==context['sha256']==digest(path),'Capture not bound to expected sealed summary digest')
    require(rows[0]['case_id']==original['case_id'] and rows[0]['status']=='ORIGINAL_OUTPUTS','Case/summary identity mismatch')
    require(read_json(path)==original,'In-memory capture differs from sealed artifact')
    presence=context.get('presence',False);validate_outputs(original,path.parent,presence)
    if presence:
        from presence_contract import validate_presence
        validate_presence(original['outputs'],path.parent)
    return {'capture_sha256':digest(path),'summary_sha256':digest(summary_path),'build_sha256':original['build_proof']['sha256'],'revision':PINS[library][1],'config_sha256':config_digest(original['settings']),'binary':binary,'presence':presence}

def verify_native(proof,execution,binary,original,original_root,target,outputs):
    expected=expected_command(binary,original,target,'native')
    expected[4]=str((original_root/original['inputs']['pcm']['path']).resolve())
    successful(execution)
    bound=verify_exact_argv(proof,execution,binary,expected)
    require(bound['author_snapshot'].get('e_source_pins')=={key:value[1] for key,value in PINS.items()},'Native library/source pin contract mismatch')
    require(set(outputs)==set(original['outputs']),'Native complete output set mismatch')
    load_records(outputs,target,'native')
    if 'featureGroups' in outputs:
        from presence_contract import validate_presence
        validate_presence(outputs,target)
    return {key:value for key,value in bound.items() if key!='author_snapshot'}
