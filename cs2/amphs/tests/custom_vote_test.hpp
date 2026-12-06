// Uses the production state machine; engine/name commands remain simulated.
void test_custom_vote(std::uint64_t id) {
    using namespace std::chrono;
    using player_vote::name_change;
    using player_vote::name_phase;
    const std::string desired="Nick \";quit\\ \xe6\xb5\x8b\xe8\xaf\x95";
    require(player_vote::valid_name(desired),"Quoted and Unicode names remain literal data");
    for(const auto& bad:std::vector<std::string>{"","   ","bad\nname",std::string(128,'x'),"\xc0\xaf","\xed\xa0\x80","\xf4\x90\x80\x80","\xc2\x85"})
        require(!player_vote::request_custom(id,bad),"Invalid/oversized UTF-8 name rejected");
    auto now=steady_clock::now();
    require(player_vote::stage_name(id,"First") && !player_vote::take(),"Choosing a name cannot initiate a vote");
    auto staged=player_vote::update_name("Original before editing",now);
    require(staged.submit=="First","Name applies before clicking vote");
    player_vote::update_name("First",now+milliseconds(10));
    require(name_change.phase==name_phase::ready && !player_vote::take(),"Acknowledged preview waits for explicit vote");
    require(player_vote::stage_name(id,"Second"),"Can choose another name before voting");
    require(player_vote::update_name("First",now+milliseconds(20)).submit=="Second" && name_change.original=="Original before editing","Repeated selection retains first original");
    player_vote::update_name("Second",now+milliseconds(30));
    player_vote::pause_preview();
    require(player_vote::update_name("Second",now+seconds(20)).submit.empty() && !player_vote::take(),"Clearing field pauses without voting or losing original");
    require(player_vote::stage_name(id,"Typed",milliseconds(350)),"Valid typed name resumes preview");
    now=steady_clock::now();
    require(player_vote::update_name("Second",now).submit.empty(),"Typing is debounced");
    require(player_vote::update_name("Second",now+milliseconds(400)).submit=="Typed","Typed name applies after pause");
    player_vote::update_name("Typed",now+milliseconds(500));
    require(!player_vote::take() && player_vote::request_custom(id,"Typed"),"Only vote button arms staged name");
    player_vote::update_name("Typed",now+milliseconds(600));
    require(player_vote::take()==id && !player_vote::take(),"One vote for selected SteamID");
    player_vote::cancel_preview();
    require(name_change.phase==name_phase::voting,"Leaving editor after vote does not restore before dispatch");
    player_vote::complete(id,"sent");
    require(player_vote::update_name("Typed",now+seconds(3)).submit=="Original before editing","Restores initial name after multiple copied and typed names");
    player_vote::update_name("Original before editing",now+seconds(3)+milliseconds(100));
    player_vote::clear();
    require(player_vote::stage_name(id,"Cancelled"),"Preview cancellation setup");
    now=steady_clock::now();
    player_vote::update_name("Original",now);player_vote::cancel_preview();
    require(player_vote::update_name("Cancelled",now+milliseconds(100)).submit=="Original" && !player_vote::take(),"Leaving before vote restores original without voting");
    player_vote::update_name("Original",now+milliseconds(200));player_vote::clear();
    now=steady_clock::now();
    require(player_vote::request_custom(id,desired) && !player_vote::take(),"Custom vote waits for observed name");
    require(!player_vote::request(id) && !player_vote::request_custom(id,"Another"),"No overlapping vote/name sessions");
    auto action=player_vote::update_name("Original",now);
    require(action.hold && action.submit==desired && name_change.original=="Original","Capture exact original before temporary change");
    action=player_vote::update_name("Original",now+milliseconds(100));
    require(action.hold && action.submit.empty() && !player_vote::take(),"No early vote and no repeated rename each frame");
    player_vote::update_name(desired,now+milliseconds(200));
    require(player_vote::take()==id && !player_vote::take(),"Replicated temporary name releases one vote for exact identity");
    player_vote::complete(id,"sent");
    action=player_vote::update_name(desired,now+seconds(1));
    require(action.hold && action.submit.empty(),"Hold temporary name briefly after dispatch");
    action=player_vote::update_name(desired,now+seconds(3));
    require(action.hold && action.submit=="Original","Successful dispatch restores previous name");
    require(!player_vote::update_name("Original",now+seconds(3)+milliseconds(100)).hold,"Observed restore releases configured name changer");

    player_vote::clear();now=steady_clock::now();
    require(player_vote::request_custom(id,"Waiting"),"Next independent custom request");
    player_vote::update_name("Prior clantag name",now);
    action=player_vote::update_name("Prior clantag name",now+seconds(6));
    require(!player_vote::take() && action.submit=="Prior clantag name" && player_vote::feedback(id).find("not confirmed")!=std::string::npos,"Unacknowledged change cancels vote and submits restoration even if old observation remains");
    player_vote::update_name("Prior clantag name",now+seconds(6)+milliseconds(100));

    player_vote::clear();now=steady_clock::now();
    require(player_vote::request_custom(id,"Temporary"),"Setup rejection path");
    player_vote::update_name("Before",now);player_vote::update_name("Temporary",now+milliseconds(100));
    require(player_vote::take()==id,"Native eligibility request");player_vote::complete(id,"ineligible");
    require(player_vote::update_name("Temporary",now+milliseconds(200)).submit=="Before","Ineligible target restores immediately");
    player_vote::update_name("Before",now+milliseconds(300));

    player_vote::clear();now=steady_clock::now();
    require(player_vote::request_custom(id,"Temporary"),"Setup missing native callback");
    player_vote::update_name("Before callback",now);player_vote::update_name("Temporary",now+milliseconds(100));
    require(player_vote::take()==id,"Native callback fixture consumes request");
    require(player_vote::update_name("Temporary",now+seconds(4)).submit=="Before callback","Missing callback expires and restores without a second vote");
    require(player_vote::update_name("Temporary",now+seconds(4)+milliseconds(100)).submit.empty(),"Restoration is not spammed every frame");
    require(player_vote::update_name("Temporary",now+seconds(5)).submit=="Before callback","Restoration retries at bounded interval");
    player_vote::update_name("Before callback",now+seconds(5)+milliseconds(100));

    player_vote::clear();now=steady_clock::now();
    require(player_vote::request_custom(id,"Temporary"),"Setup map cancellation");
    player_vote::update_name("Before map",now);player_vote::clear();
    action=player_vote::update_name({},now+seconds(20),false);
    require(!action.hold && action.submit.empty() && !player_vote::take(),"Map boundary keeps restoration but cannot vote or rename without local controller");
    require(player_vote::update_name("Temporary",now+seconds(21)).submit=="Before map","New controller restores old name");
    player_vote::update_name("Before map",now+seconds(22));

    player_vote::clear();now=steady_clock::now();
    require(player_vote::request_custom(id,"Temporary"),"Setup departed target");
    player_vote::update_name("Before",now);
    const auto roster=player_list::players;player_list::players.clear();
    require(player_vote::update_name("Temporary",now+milliseconds(100)).submit=="Before" && !player_vote::take(),"Departed target cancels and restores");
    player_list::players=roster;
    action=player_vote::update_name("Temporary",now+seconds(7));
    require(!action.hold && player_vote::feedback(id).find("restoration was not confirmed")!=std::string::npos,"Restore retries bounded and failure reported");

    player_vote::clear();now=steady_clock::now();
    require(player_vote::request_custom(id,"Temporary"),"Setup absent local controller");
    require(!player_vote::update_name({},now+seconds(6)).hold && !player_vote::take(),"No local name times out without submission or voting");
    player_vote::clear();
    // First copy succeeds; replacing it during restoration must still work.
    require(player_vote::stage_name(id,"Copied one"),"First repeated-copy fixture");
    now=steady_clock::now();
    player_vote::update_name("Initial name",now);player_vote::update_name("Copied one",now+milliseconds(10));
    player_vote::cancel_preview();
    require(player_vote::stage_name(id,"Copied two"),"Second copied name supersedes pending restore");
    require(player_vote::update_name("Copied one",now+milliseconds(20)).submit=="Copied two","Second copy actually submits a new name");
    player_vote::update_name("Copied two",now+milliseconds(30));
    require(name_change.original=="Initial name" && !player_vote::take(),"Repeated copy preserves original and never votes");
    require(player_vote::restore_previous(),"Explicit recovery starts restore");
    require(player_vote::update_name({},now+milliseconds(40)).submit=="Initial name","Unreadable current name still restores cached original on a live controller");
    // Repeated resets must not refresh restoration's timeout forever.
    player_vote::clear();
    require(!player_vote::update_name({},now+seconds(6)).hold && !player_vote::has_temporary_name(),"Empty current name cannot permanently lock copies or manual changer");
    require(player_vote::stage_name(id,"Copied three"),"Next copy accepted after unreadable-name timeout");
    player_vote::clear();

    require(player_vote::stage_name(id,"Temporary"),"Manual takeover fixture");
    now=steady_clock::now();player_vote::update_name("Initial manual name",now);
    player_vote::update_name("Temporary",now+milliseconds(10));
    require(player_vote::request_custom(id,"Temporary"),"Setup pending vote for manual takeover");
    player_vote::update_name("Temporary",now+milliseconds(20));
    require(player_vote::release_to_manual()=="Initial manual name","Manual takeover preserves original for normal name changer");
    require(!player_vote::has_temporary_name() && !player_vote::take(),"Manual edit releases suspension and cancels undispatched vote");
    player_vote::complete(id,"sent");
    require(!player_vote::update_name("Manually edited",now+seconds(10)).hold,"Late callback cannot rearm old name operation");
    player_vote::clear();
    std::cout<<"PASS: temporary-name acknowledgement, exact target, UTF-8/data validation, restore, cooldown, timeout, native rejection, map boundary and departed target\n";
}
