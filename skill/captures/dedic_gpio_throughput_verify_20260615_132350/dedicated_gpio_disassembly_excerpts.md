### hbprobe_dedic_verify_hot_iram

4ff02e98 <hbprobe_dedic_verify_hot_iram>:
4ff02e98:	1141                	addi	sp,sp,-16
4ff02e9a:	c606                	sw	ra,12(sp)
4ff02e9c:	c422                	sw	s0,8(sp)
4ff02e9e:	c226                	sw	s1,4(sp)
4ff02ea0:	882a                	mv	a6,a0
4ff02ea2:	0007a023          	sw	zero,0(a5)
4ff02ea6:	852e                	mv	a0,a1
4ff02ea8:	85b6                	mv	a1,a3
4ff02eaa:	30047473          	csrrci	s0,mstatus,8
4ff02eae:	500e04b7          	lui	s1,0x500e0
4ff02eb2:	66c1                	lui	a3,0x10
4ff02eb4:	00048493          	mv	s1,s1
4ff02eb8:	c8d4                	sw	a3,20(s1)
4ff02eba:	46dd                	li	a3,23
4ff02ebc:	06d80363          	beq	a6,a3,4ff02f22 <hbprobe_dedic_verify_hot_iram+0x8a>
4ff02ec0:	0306e363          	bltu	a3,a6,4ff02ee6 <hbprobe_dedic_verify_hot_iram+0x4e>
4ff02ec4:	4755                	li	a4,21
4ff02ec6:	04e80863          	beq	a6,a4,4ff02f16 <hbprobe_dedic_verify_hot_iram+0x7e>
4ff02eca:	4759                	li	a4,22
4ff02ecc:	04e80863          	beq	a6,a4,4ff02f1c <hbprobe_dedic_verify_hot_iram+0x84>
4ff02ed0:	4751                	li	a4,20
4ff02ed2:	02e80663          	beq	a6,a4,4ff02efe <hbprobe_dedic_verify_hot_iram+0x66>
4ff02ed6:	bad00737          	lui	a4,0xbad00
4ff02eda:	00e86833          	or	a6,a6,a4
4ff02ede:	0107a023          	sw	a6,0(a5)
4ff02ee2:	4501                	li	a0,0
4ff02ee4:	a839                	j	4ff02f02 <hbprobe_dedic_verify_hot_iram+0x6a>
4ff02ee6:	46e5                	li	a3,25
4ff02ee8:	0ad80a63          	beq	a6,a3,4ff02f9c <hbprobe_dedic_verify_hot_iram+0x104>
4ff02eec:	4769                	li	a4,26
4ff02eee:	0ae80b63          	beq	a6,a4,4ff02fa4 <hbprobe_dedic_verify_hot_iram+0x10c>
4ff02ef2:	4761                	li	a4,24
4ff02ef4:	fee811e3          	bne	a6,a4,4ff02ed6 <hbprobe_dedic_verify_hot_iram+0x3e>
4ff02ef8:	b63ff0ef          	jal	4ff02a5a <hbprobe_dedic_verify_loop_csr_reg_alt64>
4ff02efc:	a019                	j	4ff02f02 <hbprobe_dedic_verify_hot_iram+0x6a>
4ff02efe:	a04ff0ef          	jal	4ff02102 <hbprobe_dedic_verify_loop_nop64>
4ff02f02:	67c1                	lui	a5,0x10
4ff02f04:	cc9c                	sw	a5,24(s1)
4ff02f06:	8821                	andi	s0,s0,8
4ff02f08:	30042473          	csrrs	s0,mstatus,s0
4ff02f0c:	40b2                	lw	ra,12(sp)
4ff02f0e:	4422                	lw	s0,8(sp)
4ff02f10:	4492                	lw	s1,4(sp)
4ff02f12:	0141                	addi	sp,sp,16
4ff02f14:	8082                	ret
4ff02f16:	a7cff0ef          	jal	4ff02192 <hbprobe_dedic_verify_loop_csr_set64_1>
4ff02f1a:	b7e5                	j	4ff02f02 <hbprobe_dedic_verify_hot_iram+0x6a>
4ff02f1c:	b88ff0ef          	jal	4ff022a4 <hbprobe_dedic_verify_loop_csr_clear64_1>
4ff02f20:	b7cd                	j	4ff02f02 <hbprobe_dedic_verify_hot_iram+0x6a>
4ff02f22:	478d                	li	a5,3
4ff02f24:	00f59563          	bne	a1,a5,4ff02f2e <hbprobe_dedic_verify_hot_iram+0x96>
4ff02f28:	90fff0ef          	jal	4ff02836 <hbprobe_dedic_verify_loop_csr_alt64_3>
4ff02f2c:	bfd9                	j	4ff02f02 <hbprobe_dedic_verify_hot_iram+0x6a>
4ff02f2e:	47bd                	li	a5,15
4ff02f30:	00f59563          	bne	a1,a5,4ff02f3a <hbprobe_dedic_verify_hot_iram+0xa2>
4ff02f34:	a15ff0ef          	jal	4ff02948 <hbprobe_dedic_verify_loop_csr_alt64_15>
4ff02f38:	b7e9                	j	4ff02f02 <hbprobe_dedic_verify_hot_iram+0x6a>
4ff02f3a:	47a1                	li	a5,8
4ff02f3c:	04f60763          	beq	a2,a5,4ff02f8a <hbprobe_dedic_verify_hot_iram+0xf2>
4ff02f40:	00c7ee63          	bltu	a5,a2,4ff02f5c <hbprobe_dedic_verify_hot_iram+0xc4>
4ff02f44:	4789                	li	a5,2
4ff02f46:	02f60c63          	beq	a2,a5,4ff02f7e <hbprobe_dedic_verify_hot_iram+0xe6>
4ff02f4a:	4791                	li	a5,4
4ff02f4c:	02f60c63          	beq	a2,a5,4ff02f84 <hbprobe_dedic_verify_hot_iram+0xec>
4ff02f50:	4785                	li	a5,1
4ff02f52:	02f60363          	beq	a2,a5,4ff02f78 <hbprobe_dedic_verify_hot_iram+0xe0>
4ff02f56:	dbcff0ef          	jal	4ff02512 <hbprobe_dedic_verify_loop_csr_alt64_1>
4ff02f5a:	b765                	j	4ff02f02 <hbprobe_dedic_verify_hot_iram+0x6a>
4ff02f5c:	02000793          	li	a5,32
4ff02f60:	02f60863          	beq	a2,a5,4ff02f90 <hbprobe_dedic_verify_hot_iram+0xf8>
4ff02f64:	08000793          	li	a5,128
4ff02f68:	02f60763          	beq	a2,a5,4ff02f96 <hbprobe_dedic_verify_hot_iram+0xfe>
4ff02f6c:	47c1                	li	a5,16
4ff02f6e:	fef614e3          	bne	a2,a5,4ff02f56 <hbprobe_dedic_verify_hot_iram+0xbe>
4ff02f72:	cc0ff0ef          	jal	4ff02432 <hbprobe_dedic_verify_loop_csr_alt16_1>
4ff02f76:	b771                	j	4ff02f02 <hbprobe_dedic_verify_hot_iram+0x6a>
4ff02f78:	c3eff0ef          	jal	4ff023b6 <hbprobe_dedic_verify_loop_csr_alt1_1>
4ff02f7c:	b759                	j	4ff02f02 <hbprobe_dedic_verify_hot_iram+0x6a>
4ff02f7e:	c4cff0ef          	jal	4ff023ca <hbprobe_dedic_verify_loop_csr_alt2_1>
4ff02f82:	b741                	j	4ff02f02 <hbprobe_dedic_verify_hot_iram+0x6a>
4ff02f84:	c5eff0ef          	jal	4ff023e2 <hbprobe_dedic_verify_loop_csr_alt4_1>
4ff02f88:	bfad                	j	4ff02f02 <hbprobe_dedic_verify_hot_iram+0x6a>
4ff02f8a:	c78ff0ef          	jal	4ff02402 <hbprobe_dedic_verify_loop_csr_alt8_1>
4ff02f8e:	bf95                	j	4ff02f02 <hbprobe_dedic_verify_hot_iram+0x6a>
4ff02f90:	cf2ff0ef          	jal	4ff02482 <hbprobe_dedic_verify_loop_csr_alt32_1>
4ff02f94:	b7bd                	j	4ff02f02 <hbprobe_dedic_verify_hot_iram+0x6a>
4ff02f96:	e8eff0ef          	jal	4ff02624 <hbprobe_dedic_verify_loop_csr_alt128_1>
4ff02f9a:	b7a5                	j	4ff02f02 <hbprobe_dedic_verify_hot_iram+0x6a>
4ff02f9c:	863a                	mv	a2,a4
4ff02f9e:	bcfff0ef          	jal	4ff02b6c <hbprobe_dedic_verify_loop_csrw_alt64>
4ff02fa2:	b785                	j	4ff02f02 <hbprobe_dedic_verify_hot_iram+0x6a>
4ff02fa4:	31cd                	jal	4ff02c86 <hbprobe_dedic_verify_loop_write_mask_alt64>
4ff02fa6:	bfb1                	j	4ff02f02 <hbprobe_dedic_verify_hot_iram+0x6a>



### hbprobe_dedic_verify_loop_csr_alt128_1

4ff02624 <hbprobe_dedic_verify_loop_csr_alt128_1>:
4ff02624:	c00027f3          	rdcycle	a5
4ff02628:	8050f073          	csrci	0x805,1
4ff0262c:	8050e073          	csrsi	0x805,1
4ff02630:	8050f073          	csrci	0x805,1
4ff02634:	8050e073          	csrsi	0x805,1
4ff02638:	8050f073          	csrci	0x805,1
4ff0263c:	8050e073          	csrsi	0x805,1
4ff02640:	8050f073          	csrci	0x805,1
4ff02644:	8050e073          	csrsi	0x805,1
4ff02648:	8050f073          	csrci	0x805,1
4ff0264c:	8050e073          	csrsi	0x805,1
4ff02650:	8050f073          	csrci	0x805,1
4ff02654:	8050e073          	csrsi	0x805,1
4ff02658:	8050f073          	csrci	0x805,1
4ff0265c:	8050e073          	csrsi	0x805,1
4ff02660:	8050f073          	csrci	0x805,1
4ff02664:	8050e073          	csrsi	0x805,1
4ff02668:	8050f073          	csrci	0x805,1
4ff0266c:	8050e073          	csrsi	0x805,1
4ff02670:	8050f073          	csrci	0x805,1
4ff02674:	8050e073          	csrsi	0x805,1
4ff02678:	8050f073          	csrci	0x805,1
4ff0267c:	8050e073          	csrsi	0x805,1
4ff02680:	8050f073          	csrci	0x805,1
4ff02684:	8050e073          	csrsi	0x805,1
4ff02688:	8050f073          	csrci	0x805,1
4ff0268c:	8050e073          	csrsi	0x805,1
4ff02690:	8050f073          	csrci	0x805,1
4ff02694:	8050e073          	csrsi	0x805,1
4ff02698:	8050f073          	csrci	0x805,1
4ff0269c:	8050e073          	csrsi	0x805,1
4ff026a0:	8050f073          	csrci	0x805,1
4ff026a4:	8050e073          	csrsi	0x805,1
4ff026a8:	8050f073          	csrci	0x805,1
4ff026ac:	8050e073          	csrsi	0x805,1
4ff026b0:	8050f073          	csrci	0x805,1
4ff026b4:	8050e073          	csrsi	0x805,1
4ff026b8:	8050f073          	csrci	0x805,1
4ff026bc:	8050e073          	csrsi	0x805,1
4ff026c0:	8050f073          	csrci	0x805,1
4ff026c4:	8050e073          	csrsi	0x805,1
4ff026c8:	8050f073          	csrci	0x805,1
4ff026cc:	8050e073          	csrsi	0x805,1
4ff026d0:	8050f073          	csrci	0x805,1
4ff026d4:	8050e073          	csrsi	0x805,1
4ff026d8:	8050f073          	csrci	0x805,1
4ff026dc:	8050e073          	csrsi	0x805,1
4ff026e0:	8050f073          	csrci	0x805,1
4ff026e4:	8050e073          	csrsi	0x805,1
4ff026e8:	8050f073          	csrci	0x805,1
4ff026ec:	8050e073          	csrsi	0x805,1
4ff026f0:	8050f073          	csrci	0x805,1
4ff026f4:	8050e073          	csrsi	0x805,1
4ff026f8:	8050f073          	csrci	0x805,1
4ff026fc:	8050e073          	csrsi	0x805,1
4ff02700:	8050f073          	csrci	0x805,1
4ff02704:	8050e073          	csrsi	0x805,1
4ff02708:	8050f073          	csrci	0x805,1
4ff0270c:	8050e073          	csrsi	0x805,1
4ff02710:	8050f073          	csrci	0x805,1
4ff02714:	8050e073          	csrsi	0x805,1
4ff02718:	8050f073          	csrci	0x805,1
4ff0271c:	8050e073          	csrsi	0x805,1
4ff02720:	8050f073          	csrci	0x805,1
4ff02724:	8050e073          	csrsi	0x805,1
4ff02728:	8050f073          	csrci	0x805,1
4ff0272c:	8050e073          	csrsi	0x805,1
4ff02730:	8050f073          	csrci	0x805,1
4ff02734:	8050e073          	csrsi	0x805,1
4ff02738:	8050f073          	csrci	0x805,1
4ff0273c:	8050e073          	csrsi	0x805,1
4ff02740:	8050f073          	csrci	0x805,1
4ff02744:	8050e073          	csrsi	0x805,1
4ff02748:	8050f073          	csrci	0x805,1
4ff0274c:	8050e073          	csrsi	0x805,1
4ff02750:	8050f073          	csrci	0x805,1
4ff02754:	8050e073          	csrsi	0x805,1
4ff02758:	8050f073          	csrci	0x805,1
4ff0275c:	8050e073          	csrsi	0x805,1
4ff02760:	8050f073          	csrci	0x805,1
4ff02764:	8050e073          	csrsi	0x805,1
4ff02768:	8050f073          	csrci	0x805,1
4ff0276c:	8050e073          	csrsi	0x805,1
4ff02770:	8050f073          	csrci	0x805,1
4ff02774:	8050e073          	csrsi	0x805,1
4ff02778:	8050f073          	csrci	0x805,1
4ff0277c:	8050e073          	csrsi	0x805,1
4ff02780:	8050f073          	csrci	0x805,1
4ff02784:	8050e073          	csrsi	0x805,1
4ff02788:	8050f073          	csrci	0x805,1
4ff0278c:	8050e073          	csrsi	0x805,1
4ff02790:	8050f073          	csrci	0x805,1
4ff02794:	8050e073          	csrsi	0x805,1
4ff02798:	8050f073          	csrci	0x805,1
4ff0279c:	8050e073          	csrsi	0x805,1
4ff027a0:	8050f073          	csrci	0x805,1
4ff027a4:	8050e073          	csrsi	0x805,1
4ff027a8:	8050f073          	csrci	0x805,1
4ff027ac:	8050e073          	csrsi	0x805,1
4ff027b0:	8050f073          	csrci	0x805,1
4ff027b4:	8050e073          	csrsi	0x805,1
4ff027b8:	8050f073          	csrci	0x805,1
4ff027bc:	8050e073          	csrsi	0x805,1
4ff027c0:	8050f073          	csrci	0x805,1
4ff027c4:	8050e073          	csrsi	0x805,1
4ff027c8:	8050f073          	csrci	0x805,1
4ff027cc:	8050e073          	csrsi	0x805,1
4ff027d0:	8050f073          	csrci	0x805,1
4ff027d4:	8050e073          	csrsi	0x805,1
4ff027d8:	8050f073          	csrci	0x805,1
4ff027dc:	8050e073          	csrsi	0x805,1
4ff027e0:	8050f073          	csrci	0x805,1
4ff027e4:	8050e073          	csrsi	0x805,1
4ff027e8:	8050f073          	csrci	0x805,1
4ff027ec:	8050e073          	csrsi	0x805,1
4ff027f0:	8050f073          	csrci	0x805,1
4ff027f4:	8050e073          	csrsi	0x805,1
4ff027f8:	8050f073          	csrci	0x805,1
4ff027fc:	8050e073          	csrsi	0x805,1
4ff02800:	8050f073          	csrci	0x805,1
4ff02804:	8050e073          	csrsi	0x805,1
4ff02808:	8050f073          	csrci	0x805,1
4ff0280c:	8050e073          	csrsi	0x805,1
4ff02810:	8050f073          	csrci	0x805,1
4ff02814:	8050e073          	csrsi	0x805,1
4ff02818:	8050f073          	csrci	0x805,1
4ff0281c:	8050e073          	csrsi	0x805,1
4ff02820:	8050f073          	csrci	0x805,1
4ff02824:	8050e073          	csrsi	0x805,1
4ff02828:	157d                	addi	a0,a0,-1
4ff0282a:	de051fe3          	bnez	a0,4ff02628 <hbprobe_dedic_verify_loop_csr_alt128_1+0x4>
4ff0282e:	c0002573          	rdcycle	a0
4ff02832:	8d1d                	sub	a0,a0,a5
4ff02834:	8082                	ret



### hbprobe_dedic_verify_loop_csr_alt16_1

4ff02432 <hbprobe_dedic_verify_loop_csr_alt16_1>:
4ff02432:	c00027f3          	rdcycle	a5
4ff02436:	8050f073          	csrci	0x805,1
4ff0243a:	8050e073          	csrsi	0x805,1
4ff0243e:	8050f073          	csrci	0x805,1
4ff02442:	8050e073          	csrsi	0x805,1
4ff02446:	8050f073          	csrci	0x805,1
4ff0244a:	8050e073          	csrsi	0x805,1
4ff0244e:	8050f073          	csrci	0x805,1
4ff02452:	8050e073          	csrsi	0x805,1
4ff02456:	8050f073          	csrci	0x805,1
4ff0245a:	8050e073          	csrsi	0x805,1
4ff0245e:	8050f073          	csrci	0x805,1
4ff02462:	8050e073          	csrsi	0x805,1
4ff02466:	8050f073          	csrci	0x805,1
4ff0246a:	8050e073          	csrsi	0x805,1
4ff0246e:	8050f073          	csrci	0x805,1
4ff02472:	8050e073          	csrsi	0x805,1
4ff02476:	157d                	addi	a0,a0,-1
4ff02478:	fd5d                	bnez	a0,4ff02436 <hbprobe_dedic_verify_loop_csr_alt16_1+0x4>
4ff0247a:	c0002573          	rdcycle	a0
4ff0247e:	8d1d                	sub	a0,a0,a5
4ff02480:	8082                	ret



### hbprobe_dedic_verify_loop_csr_alt1_1

4ff023b6 <hbprobe_dedic_verify_loop_csr_alt1_1>:
4ff023b6:	c00027f3          	rdcycle	a5
4ff023ba:	8050f073          	csrci	0x805,1
4ff023be:	157d                	addi	a0,a0,-1
4ff023c0:	fd6d                	bnez	a0,4ff023ba <hbprobe_dedic_verify_loop_csr_alt1_1+0x4>
4ff023c2:	c0002573          	rdcycle	a0
4ff023c6:	8d1d                	sub	a0,a0,a5
4ff023c8:	8082                	ret



### hbprobe_dedic_verify_loop_csr_alt2_1

4ff023ca <hbprobe_dedic_verify_loop_csr_alt2_1>:
4ff023ca:	c00027f3          	rdcycle	a5
4ff023ce:	8050f073          	csrci	0x805,1
4ff023d2:	8050e073          	csrsi	0x805,1
4ff023d6:	157d                	addi	a0,a0,-1
4ff023d8:	f97d                	bnez	a0,4ff023ce <hbprobe_dedic_verify_loop_csr_alt2_1+0x4>
4ff023da:	c0002573          	rdcycle	a0
4ff023de:	8d1d                	sub	a0,a0,a5
4ff023e0:	8082                	ret



### hbprobe_dedic_verify_loop_csr_alt32_1

4ff02482 <hbprobe_dedic_verify_loop_csr_alt32_1>:
4ff02482:	c00027f3          	rdcycle	a5
4ff02486:	8050f073          	csrci	0x805,1
4ff0248a:	8050e073          	csrsi	0x805,1
4ff0248e:	8050f073          	csrci	0x805,1
4ff02492:	8050e073          	csrsi	0x805,1
4ff02496:	8050f073          	csrci	0x805,1
4ff0249a:	8050e073          	csrsi	0x805,1
4ff0249e:	8050f073          	csrci	0x805,1
4ff024a2:	8050e073          	csrsi	0x805,1
4ff024a6:	8050f073          	csrci	0x805,1
4ff024aa:	8050e073          	csrsi	0x805,1
4ff024ae:	8050f073          	csrci	0x805,1
4ff024b2:	8050e073          	csrsi	0x805,1
4ff024b6:	8050f073          	csrci	0x805,1
4ff024ba:	8050e073          	csrsi	0x805,1
4ff024be:	8050f073          	csrci	0x805,1
4ff024c2:	8050e073          	csrsi	0x805,1
4ff024c6:	8050f073          	csrci	0x805,1
4ff024ca:	8050e073          	csrsi	0x805,1
4ff024ce:	8050f073          	csrci	0x805,1
4ff024d2:	8050e073          	csrsi	0x805,1
4ff024d6:	8050f073          	csrci	0x805,1
4ff024da:	8050e073          	csrsi	0x805,1
4ff024de:	8050f073          	csrci	0x805,1
4ff024e2:	8050e073          	csrsi	0x805,1
4ff024e6:	8050f073          	csrci	0x805,1
4ff024ea:	8050e073          	csrsi	0x805,1
4ff024ee:	8050f073          	csrci	0x805,1
4ff024f2:	8050e073          	csrsi	0x805,1
4ff024f6:	8050f073          	csrci	0x805,1
4ff024fa:	8050e073          	csrsi	0x805,1
4ff024fe:	8050f073          	csrci	0x805,1
4ff02502:	8050e073          	csrsi	0x805,1
4ff02506:	157d                	addi	a0,a0,-1
4ff02508:	fd3d                	bnez	a0,4ff02486 <hbprobe_dedic_verify_loop_csr_alt32_1+0x4>
4ff0250a:	c0002573          	rdcycle	a0
4ff0250e:	8d1d                	sub	a0,a0,a5
4ff02510:	8082                	ret



### hbprobe_dedic_verify_loop_csr_alt4_1

4ff023e2 <hbprobe_dedic_verify_loop_csr_alt4_1>:
4ff023e2:	c00027f3          	rdcycle	a5
4ff023e6:	8050f073          	csrci	0x805,1
4ff023ea:	8050e073          	csrsi	0x805,1
4ff023ee:	8050f073          	csrci	0x805,1
4ff023f2:	8050e073          	csrsi	0x805,1
4ff023f6:	157d                	addi	a0,a0,-1
4ff023f8:	f57d                	bnez	a0,4ff023e6 <hbprobe_dedic_verify_loop_csr_alt4_1+0x4>
4ff023fa:	c0002573          	rdcycle	a0
4ff023fe:	8d1d                	sub	a0,a0,a5
4ff02400:	8082                	ret



### hbprobe_dedic_verify_loop_csr_alt64_1

4ff02512 <hbprobe_dedic_verify_loop_csr_alt64_1>:
4ff02512:	c00027f3          	rdcycle	a5
4ff02516:	8050f073          	csrci	0x805,1
4ff0251a:	8050e073          	csrsi	0x805,1
4ff0251e:	8050f073          	csrci	0x805,1
4ff02522:	8050e073          	csrsi	0x805,1
4ff02526:	8050f073          	csrci	0x805,1
4ff0252a:	8050e073          	csrsi	0x805,1
4ff0252e:	8050f073          	csrci	0x805,1
4ff02532:	8050e073          	csrsi	0x805,1
4ff02536:	8050f073          	csrci	0x805,1
4ff0253a:	8050e073          	csrsi	0x805,1
4ff0253e:	8050f073          	csrci	0x805,1
4ff02542:	8050e073          	csrsi	0x805,1
4ff02546:	8050f073          	csrci	0x805,1
4ff0254a:	8050e073          	csrsi	0x805,1
4ff0254e:	8050f073          	csrci	0x805,1
4ff02552:	8050e073          	csrsi	0x805,1
4ff02556:	8050f073          	csrci	0x805,1
4ff0255a:	8050e073          	csrsi	0x805,1
4ff0255e:	8050f073          	csrci	0x805,1
4ff02562:	8050e073          	csrsi	0x805,1
4ff02566:	8050f073          	csrci	0x805,1
4ff0256a:	8050e073          	csrsi	0x805,1
4ff0256e:	8050f073          	csrci	0x805,1
4ff02572:	8050e073          	csrsi	0x805,1
4ff02576:	8050f073          	csrci	0x805,1
4ff0257a:	8050e073          	csrsi	0x805,1
4ff0257e:	8050f073          	csrci	0x805,1
4ff02582:	8050e073          	csrsi	0x805,1
4ff02586:	8050f073          	csrci	0x805,1
4ff0258a:	8050e073          	csrsi	0x805,1
4ff0258e:	8050f073          	csrci	0x805,1
4ff02592:	8050e073          	csrsi	0x805,1
4ff02596:	8050f073          	csrci	0x805,1
4ff0259a:	8050e073          	csrsi	0x805,1
4ff0259e:	8050f073          	csrci	0x805,1
4ff025a2:	8050e073          	csrsi	0x805,1
4ff025a6:	8050f073          	csrci	0x805,1
4ff025aa:	8050e073          	csrsi	0x805,1
4ff025ae:	8050f073          	csrci	0x805,1
4ff025b2:	8050e073          	csrsi	0x805,1
4ff025b6:	8050f073          	csrci	0x805,1
4ff025ba:	8050e073          	csrsi	0x805,1
4ff025be:	8050f073          	csrci	0x805,1
4ff025c2:	8050e073          	csrsi	0x805,1
4ff025c6:	8050f073          	csrci	0x805,1
4ff025ca:	8050e073          	csrsi	0x805,1
4ff025ce:	8050f073          	csrci	0x805,1
4ff025d2:	8050e073          	csrsi	0x805,1
4ff025d6:	8050f073          	csrci	0x805,1
4ff025da:	8050e073          	csrsi	0x805,1
4ff025de:	8050f073          	csrci	0x805,1
4ff025e2:	8050e073          	csrsi	0x805,1
4ff025e6:	8050f073          	csrci	0x805,1
4ff025ea:	8050e073          	csrsi	0x805,1
4ff025ee:	8050f073          	csrci	0x805,1
4ff025f2:	8050e073          	csrsi	0x805,1
4ff025f6:	8050f073          	csrci	0x805,1
4ff025fa:	8050e073          	csrsi	0x805,1
4ff025fe:	8050f073          	csrci	0x805,1
4ff02602:	8050e073          	csrsi	0x805,1
4ff02606:	8050f073          	csrci	0x805,1
4ff0260a:	8050e073          	csrsi	0x805,1
4ff0260e:	8050f073          	csrci	0x805,1
4ff02612:	8050e073          	csrsi	0x805,1
4ff02616:	157d                	addi	a0,a0,-1
4ff02618:	ee051fe3          	bnez	a0,4ff02516 <hbprobe_dedic_verify_loop_csr_alt64_1+0x4>
4ff0261c:	c0002573          	rdcycle	a0
4ff02620:	8d1d                	sub	a0,a0,a5
4ff02622:	8082                	ret



### hbprobe_dedic_verify_loop_csr_alt64_15

4ff02948 <hbprobe_dedic_verify_loop_csr_alt64_15>:
4ff02948:	c00027f3          	rdcycle	a5
4ff0294c:	8057f073          	csrci	0x805,15
4ff02950:	8057e073          	csrsi	0x805,15
4ff02954:	8057f073          	csrci	0x805,15
4ff02958:	8057e073          	csrsi	0x805,15
4ff0295c:	8057f073          	csrci	0x805,15
4ff02960:	8057e073          	csrsi	0x805,15
4ff02964:	8057f073          	csrci	0x805,15
4ff02968:	8057e073          	csrsi	0x805,15
4ff0296c:	8057f073          	csrci	0x805,15
4ff02970:	8057e073          	csrsi	0x805,15
4ff02974:	8057f073          	csrci	0x805,15
4ff02978:	8057e073          	csrsi	0x805,15
4ff0297c:	8057f073          	csrci	0x805,15
4ff02980:	8057e073          	csrsi	0x805,15
4ff02984:	8057f073          	csrci	0x805,15
4ff02988:	8057e073          	csrsi	0x805,15
4ff0298c:	8057f073          	csrci	0x805,15
4ff02990:	8057e073          	csrsi	0x805,15
4ff02994:	8057f073          	csrci	0x805,15
4ff02998:	8057e073          	csrsi	0x805,15
4ff0299c:	8057f073          	csrci	0x805,15
4ff029a0:	8057e073          	csrsi	0x805,15
4ff029a4:	8057f073          	csrci	0x805,15
4ff029a8:	8057e073          	csrsi	0x805,15
4ff029ac:	8057f073          	csrci	0x805,15
4ff029b0:	8057e073          	csrsi	0x805,15
4ff029b4:	8057f073          	csrci	0x805,15
4ff029b8:	8057e073          	csrsi	0x805,15
4ff029bc:	8057f073          	csrci	0x805,15
4ff029c0:	8057e073          	csrsi	0x805,15
4ff029c4:	8057f073          	csrci	0x805,15
4ff029c8:	8057e073          	csrsi	0x805,15
4ff029cc:	8057f073          	csrci	0x805,15
4ff029d0:	8057e073          	csrsi	0x805,15
4ff029d4:	8057f073          	csrci	0x805,15
4ff029d8:	8057e073          	csrsi	0x805,15
4ff029dc:	8057f073          	csrci	0x805,15
4ff029e0:	8057e073          	csrsi	0x805,15
4ff029e4:	8057f073          	csrci	0x805,15
4ff029e8:	8057e073          	csrsi	0x805,15
4ff029ec:	8057f073          	csrci	0x805,15
4ff029f0:	8057e073          	csrsi	0x805,15
4ff029f4:	8057f073          	csrci	0x805,15
4ff029f8:	8057e073          	csrsi	0x805,15
4ff029fc:	8057f073          	csrci	0x805,15
4ff02a00:	8057e073          	csrsi	0x805,15
4ff02a04:	8057f073          	csrci	0x805,15
4ff02a08:	8057e073          	csrsi	0x805,15
4ff02a0c:	8057f073          	csrci	0x805,15
4ff02a10:	8057e073          	csrsi	0x805,15
4ff02a14:	8057f073          	csrci	0x805,15
4ff02a18:	8057e073          	csrsi	0x805,15
4ff02a1c:	8057f073          	csrci	0x805,15
4ff02a20:	8057e073          	csrsi	0x805,15
4ff02a24:	8057f073          	csrci	0x805,15
4ff02a28:	8057e073          	csrsi	0x805,15
4ff02a2c:	8057f073          	csrci	0x805,15
4ff02a30:	8057e073          	csrsi	0x805,15
4ff02a34:	8057f073          	csrci	0x805,15
4ff02a38:	8057e073          	csrsi	0x805,15
4ff02a3c:	8057f073          	csrci	0x805,15
4ff02a40:	8057e073          	csrsi	0x805,15
4ff02a44:	8057f073          	csrci	0x805,15
4ff02a48:	8057e073          	csrsi	0x805,15
4ff02a4c:	157d                	addi	a0,a0,-1
4ff02a4e:	ee051fe3          	bnez	a0,4ff0294c <hbprobe_dedic_verify_loop_csr_alt64_15+0x4>
4ff02a52:	c0002573          	rdcycle	a0
4ff02a56:	8d1d                	sub	a0,a0,a5
4ff02a58:	8082                	ret



### hbprobe_dedic_verify_loop_csr_alt64_3

4ff02836 <hbprobe_dedic_verify_loop_csr_alt64_3>:
4ff02836:	c00027f3          	rdcycle	a5
4ff0283a:	8051f073          	csrci	0x805,3
4ff0283e:	8051e073          	csrsi	0x805,3
4ff02842:	8051f073          	csrci	0x805,3
4ff02846:	8051e073          	csrsi	0x805,3
4ff0284a:	8051f073          	csrci	0x805,3
4ff0284e:	8051e073          	csrsi	0x805,3
4ff02852:	8051f073          	csrci	0x805,3
4ff02856:	8051e073          	csrsi	0x805,3
4ff0285a:	8051f073          	csrci	0x805,3
4ff0285e:	8051e073          	csrsi	0x805,3
4ff02862:	8051f073          	csrci	0x805,3
4ff02866:	8051e073          	csrsi	0x805,3
4ff0286a:	8051f073          	csrci	0x805,3
4ff0286e:	8051e073          	csrsi	0x805,3
4ff02872:	8051f073          	csrci	0x805,3
4ff02876:	8051e073          	csrsi	0x805,3
4ff0287a:	8051f073          	csrci	0x805,3
4ff0287e:	8051e073          	csrsi	0x805,3
4ff02882:	8051f073          	csrci	0x805,3
4ff02886:	8051e073          	csrsi	0x805,3
4ff0288a:	8051f073          	csrci	0x805,3
4ff0288e:	8051e073          	csrsi	0x805,3
4ff02892:	8051f073          	csrci	0x805,3
4ff02896:	8051e073          	csrsi	0x805,3
4ff0289a:	8051f073          	csrci	0x805,3
4ff0289e:	8051e073          	csrsi	0x805,3
4ff028a2:	8051f073          	csrci	0x805,3
4ff028a6:	8051e073          	csrsi	0x805,3
4ff028aa:	8051f073          	csrci	0x805,3
4ff028ae:	8051e073          	csrsi	0x805,3
4ff028b2:	8051f073          	csrci	0x805,3
4ff028b6:	8051e073          	csrsi	0x805,3
4ff028ba:	8051f073          	csrci	0x805,3
4ff028be:	8051e073          	csrsi	0x805,3
4ff028c2:	8051f073          	csrci	0x805,3
4ff028c6:	8051e073          	csrsi	0x805,3
4ff028ca:	8051f073          	csrci	0x805,3
4ff028ce:	8051e073          	csrsi	0x805,3
4ff028d2:	8051f073          	csrci	0x805,3
4ff028d6:	8051e073          	csrsi	0x805,3
4ff028da:	8051f073          	csrci	0x805,3
4ff028de:	8051e073          	csrsi	0x805,3
4ff028e2:	8051f073          	csrci	0x805,3
4ff028e6:	8051e073          	csrsi	0x805,3
4ff028ea:	8051f073          	csrci	0x805,3
4ff028ee:	8051e073          	csrsi	0x805,3
4ff028f2:	8051f073          	csrci	0x805,3
4ff028f6:	8051e073          	csrsi	0x805,3
4ff028fa:	8051f073          	csrci	0x805,3
4ff028fe:	8051e073          	csrsi	0x805,3
4ff02902:	8051f073          	csrci	0x805,3
4ff02906:	8051e073          	csrsi	0x805,3
4ff0290a:	8051f073          	csrci	0x805,3
4ff0290e:	8051e073          	csrsi	0x805,3
4ff02912:	8051f073          	csrci	0x805,3
4ff02916:	8051e073          	csrsi	0x805,3
4ff0291a:	8051f073          	csrci	0x805,3
4ff0291e:	8051e073          	csrsi	0x805,3
4ff02922:	8051f073          	csrci	0x805,3
4ff02926:	8051e073          	csrsi	0x805,3
4ff0292a:	8051f073          	csrci	0x805,3
4ff0292e:	8051e073          	csrsi	0x805,3
4ff02932:	8051f073          	csrci	0x805,3
4ff02936:	8051e073          	csrsi	0x805,3
4ff0293a:	157d                	addi	a0,a0,-1
4ff0293c:	ee051fe3          	bnez	a0,4ff0283a <hbprobe_dedic_verify_loop_csr_alt64_3+0x4>
4ff02940:	c0002573          	rdcycle	a0
4ff02944:	8d1d                	sub	a0,a0,a5
4ff02946:	8082                	ret



### hbprobe_dedic_verify_loop_csr_alt8_1

4ff02402 <hbprobe_dedic_verify_loop_csr_alt8_1>:
4ff02402:	c00027f3          	rdcycle	a5
4ff02406:	8050f073          	csrci	0x805,1
4ff0240a:	8050e073          	csrsi	0x805,1
4ff0240e:	8050f073          	csrci	0x805,1
4ff02412:	8050e073          	csrsi	0x805,1
4ff02416:	8050f073          	csrci	0x805,1
4ff0241a:	8050e073          	csrsi	0x805,1
4ff0241e:	8050f073          	csrci	0x805,1
4ff02422:	8050e073          	csrsi	0x805,1
4ff02426:	157d                	addi	a0,a0,-1
4ff02428:	fd79                	bnez	a0,4ff02406 <hbprobe_dedic_verify_loop_csr_alt8_1+0x4>
4ff0242a:	c0002573          	rdcycle	a0
4ff0242e:	8d1d                	sub	a0,a0,a5
4ff02430:	8082                	ret



### hbprobe_dedic_verify_loop_csr_clear64_1

4ff022a4 <hbprobe_dedic_verify_loop_csr_clear64_1>:
4ff022a4:	c00027f3          	rdcycle	a5
4ff022a8:	8050f073          	csrci	0x805,1
4ff022ac:	8050f073          	csrci	0x805,1
4ff022b0:	8050f073          	csrci	0x805,1
4ff022b4:	8050f073          	csrci	0x805,1
4ff022b8:	8050f073          	csrci	0x805,1
4ff022bc:	8050f073          	csrci	0x805,1
4ff022c0:	8050f073          	csrci	0x805,1
4ff022c4:	8050f073          	csrci	0x805,1
4ff022c8:	8050f073          	csrci	0x805,1
4ff022cc:	8050f073          	csrci	0x805,1
4ff022d0:	8050f073          	csrci	0x805,1
4ff022d4:	8050f073          	csrci	0x805,1
4ff022d8:	8050f073          	csrci	0x805,1
4ff022dc:	8050f073          	csrci	0x805,1
4ff022e0:	8050f073          	csrci	0x805,1
4ff022e4:	8050f073          	csrci	0x805,1
4ff022e8:	8050f073          	csrci	0x805,1
4ff022ec:	8050f073          	csrci	0x805,1
4ff022f0:	8050f073          	csrci	0x805,1
4ff022f4:	8050f073          	csrci	0x805,1
4ff022f8:	8050f073          	csrci	0x805,1
4ff022fc:	8050f073          	csrci	0x805,1
4ff02300:	8050f073          	csrci	0x805,1
4ff02304:	8050f073          	csrci	0x805,1
4ff02308:	8050f073          	csrci	0x805,1
4ff0230c:	8050f073          	csrci	0x805,1
4ff02310:	8050f073          	csrci	0x805,1
4ff02314:	8050f073          	csrci	0x805,1
4ff02318:	8050f073          	csrci	0x805,1
4ff0231c:	8050f073          	csrci	0x805,1
4ff02320:	8050f073          	csrci	0x805,1
4ff02324:	8050f073          	csrci	0x805,1
4ff02328:	8050f073          	csrci	0x805,1
4ff0232c:	8050f073          	csrci	0x805,1
4ff02330:	8050f073          	csrci	0x805,1
4ff02334:	8050f073          	csrci	0x805,1
4ff02338:	8050f073          	csrci	0x805,1
4ff0233c:	8050f073          	csrci	0x805,1
4ff02340:	8050f073          	csrci	0x805,1
4ff02344:	8050f073          	csrci	0x805,1
4ff02348:	8050f073          	csrci	0x805,1
4ff0234c:	8050f073          	csrci	0x805,1
4ff02350:	8050f073          	csrci	0x805,1
4ff02354:	8050f073          	csrci	0x805,1
4ff02358:	8050f073          	csrci	0x805,1
4ff0235c:	8050f073          	csrci	0x805,1
4ff02360:	8050f073          	csrci	0x805,1
4ff02364:	8050f073          	csrci	0x805,1
4ff02368:	8050f073          	csrci	0x805,1
4ff0236c:	8050f073          	csrci	0x805,1
4ff02370:	8050f073          	csrci	0x805,1
4ff02374:	8050f073          	csrci	0x805,1
4ff02378:	8050f073          	csrci	0x805,1
4ff0237c:	8050f073          	csrci	0x805,1
4ff02380:	8050f073          	csrci	0x805,1
4ff02384:	8050f073          	csrci	0x805,1
4ff02388:	8050f073          	csrci	0x805,1
4ff0238c:	8050f073          	csrci	0x805,1
4ff02390:	8050f073          	csrci	0x805,1
4ff02394:	8050f073          	csrci	0x805,1
4ff02398:	8050f073          	csrci	0x805,1
4ff0239c:	8050f073          	csrci	0x805,1
4ff023a0:	8050f073          	csrci	0x805,1
4ff023a4:	8050f073          	csrci	0x805,1
4ff023a8:	157d                	addi	a0,a0,-1
4ff023aa:	ee051fe3          	bnez	a0,4ff022a8 <hbprobe_dedic_verify_loop_csr_clear64_1+0x4>
4ff023ae:	c0002573          	rdcycle	a0
4ff023b2:	8d1d                	sub	a0,a0,a5
4ff023b4:	8082                	ret



### hbprobe_dedic_verify_loop_csr_reg_alt64

4ff02a5a <hbprobe_dedic_verify_loop_csr_reg_alt64>:
4ff02a5a:	c00027f3          	rdcycle	a5
4ff02a5e:	8055b073          	csrc	0x805,a1
4ff02a62:	8055a073          	csrs	0x805,a1
4ff02a66:	8055b073          	csrc	0x805,a1
4ff02a6a:	8055a073          	csrs	0x805,a1
4ff02a6e:	8055b073          	csrc	0x805,a1
4ff02a72:	8055a073          	csrs	0x805,a1
4ff02a76:	8055b073          	csrc	0x805,a1
4ff02a7a:	8055a073          	csrs	0x805,a1
4ff02a7e:	8055b073          	csrc	0x805,a1
4ff02a82:	8055a073          	csrs	0x805,a1
4ff02a86:	8055b073          	csrc	0x805,a1
4ff02a8a:	8055a073          	csrs	0x805,a1
4ff02a8e:	8055b073          	csrc	0x805,a1
4ff02a92:	8055a073          	csrs	0x805,a1
4ff02a96:	8055b073          	csrc	0x805,a1
4ff02a9a:	8055a073          	csrs	0x805,a1
4ff02a9e:	8055b073          	csrc	0x805,a1
4ff02aa2:	8055a073          	csrs	0x805,a1
4ff02aa6:	8055b073          	csrc	0x805,a1
4ff02aaa:	8055a073          	csrs	0x805,a1
4ff02aae:	8055b073          	csrc	0x805,a1
4ff02ab2:	8055a073          	csrs	0x805,a1
4ff02ab6:	8055b073          	csrc	0x805,a1
4ff02aba:	8055a073          	csrs	0x805,a1
4ff02abe:	8055b073          	csrc	0x805,a1
4ff02ac2:	8055a073          	csrs	0x805,a1
4ff02ac6:	8055b073          	csrc	0x805,a1
4ff02aca:	8055a073          	csrs	0x805,a1
4ff02ace:	8055b073          	csrc	0x805,a1
4ff02ad2:	8055a073          	csrs	0x805,a1
4ff02ad6:	8055b073          	csrc	0x805,a1
4ff02ada:	8055a073          	csrs	0x805,a1
4ff02ade:	8055b073          	csrc	0x805,a1
4ff02ae2:	8055a073          	csrs	0x805,a1
4ff02ae6:	8055b073          	csrc	0x805,a1
4ff02aea:	8055a073          	csrs	0x805,a1
4ff02aee:	8055b073          	csrc	0x805,a1
4ff02af2:	8055a073          	csrs	0x805,a1
4ff02af6:	8055b073          	csrc	0x805,a1
4ff02afa:	8055a073          	csrs	0x805,a1
4ff02afe:	8055b073          	csrc	0x805,a1
4ff02b02:	8055a073          	csrs	0x805,a1
4ff02b06:	8055b073          	csrc	0x805,a1
4ff02b0a:	8055a073          	csrs	0x805,a1
4ff02b0e:	8055b073          	csrc	0x805,a1
4ff02b12:	8055a073          	csrs	0x805,a1
4ff02b16:	8055b073          	csrc	0x805,a1
4ff02b1a:	8055a073          	csrs	0x805,a1
4ff02b1e:	8055b073          	csrc	0x805,a1
4ff02b22:	8055a073          	csrs	0x805,a1
4ff02b26:	8055b073          	csrc	0x805,a1
4ff02b2a:	8055a073          	csrs	0x805,a1
4ff02b2e:	8055b073          	csrc	0x805,a1
4ff02b32:	8055a073          	csrs	0x805,a1
4ff02b36:	8055b073          	csrc	0x805,a1
4ff02b3a:	8055a073          	csrs	0x805,a1
4ff02b3e:	8055b073          	csrc	0x805,a1
4ff02b42:	8055a073          	csrs	0x805,a1
4ff02b46:	8055b073          	csrc	0x805,a1
4ff02b4a:	8055a073          	csrs	0x805,a1
4ff02b4e:	8055b073          	csrc	0x805,a1
4ff02b52:	8055a073          	csrs	0x805,a1
4ff02b56:	8055b073          	csrc	0x805,a1
4ff02b5a:	8055a073          	csrs	0x805,a1
4ff02b5e:	157d                	addi	a0,a0,-1
4ff02b60:	ee051fe3          	bnez	a0,4ff02a5e <hbprobe_dedic_verify_loop_csr_reg_alt64+0x4>
4ff02b64:	c0002573          	rdcycle	a0
4ff02b68:	8d1d                	sub	a0,a0,a5
4ff02b6a:	8082                	ret



### hbprobe_dedic_verify_loop_csr_set64_1

4ff02192 <hbprobe_dedic_verify_loop_csr_set64_1>:
4ff02192:	c00027f3          	rdcycle	a5
4ff02196:	8050e073          	csrsi	0x805,1
4ff0219a:	8050e073          	csrsi	0x805,1
4ff0219e:	8050e073          	csrsi	0x805,1
4ff021a2:	8050e073          	csrsi	0x805,1
4ff021a6:	8050e073          	csrsi	0x805,1
4ff021aa:	8050e073          	csrsi	0x805,1
4ff021ae:	8050e073          	csrsi	0x805,1
4ff021b2:	8050e073          	csrsi	0x805,1
4ff021b6:	8050e073          	csrsi	0x805,1
4ff021ba:	8050e073          	csrsi	0x805,1
4ff021be:	8050e073          	csrsi	0x805,1
4ff021c2:	8050e073          	csrsi	0x805,1
4ff021c6:	8050e073          	csrsi	0x805,1
4ff021ca:	8050e073          	csrsi	0x805,1
4ff021ce:	8050e073          	csrsi	0x805,1
4ff021d2:	8050e073          	csrsi	0x805,1
4ff021d6:	8050e073          	csrsi	0x805,1
4ff021da:	8050e073          	csrsi	0x805,1
4ff021de:	8050e073          	csrsi	0x805,1
4ff021e2:	8050e073          	csrsi	0x805,1
4ff021e6:	8050e073          	csrsi	0x805,1
4ff021ea:	8050e073          	csrsi	0x805,1
4ff021ee:	8050e073          	csrsi	0x805,1
4ff021f2:	8050e073          	csrsi	0x805,1
4ff021f6:	8050e073          	csrsi	0x805,1
4ff021fa:	8050e073          	csrsi	0x805,1
4ff021fe:	8050e073          	csrsi	0x805,1
4ff02202:	8050e073          	csrsi	0x805,1
4ff02206:	8050e073          	csrsi	0x805,1
4ff0220a:	8050e073          	csrsi	0x805,1
4ff0220e:	8050e073          	csrsi	0x805,1
4ff02212:	8050e073          	csrsi	0x805,1
4ff02216:	8050e073          	csrsi	0x805,1
4ff0221a:	8050e073          	csrsi	0x805,1
4ff0221e:	8050e073          	csrsi	0x805,1
4ff02222:	8050e073          	csrsi	0x805,1
4ff02226:	8050e073          	csrsi	0x805,1
4ff0222a:	8050e073          	csrsi	0x805,1
4ff0222e:	8050e073          	csrsi	0x805,1
4ff02232:	8050e073          	csrsi	0x805,1
4ff02236:	8050e073          	csrsi	0x805,1
4ff0223a:	8050e073          	csrsi	0x805,1
4ff0223e:	8050e073          	csrsi	0x805,1
4ff02242:	8050e073          	csrsi	0x805,1
4ff02246:	8050e073          	csrsi	0x805,1
4ff0224a:	8050e073          	csrsi	0x805,1
4ff0224e:	8050e073          	csrsi	0x805,1
4ff02252:	8050e073          	csrsi	0x805,1
4ff02256:	8050e073          	csrsi	0x805,1
4ff0225a:	8050e073          	csrsi	0x805,1
4ff0225e:	8050e073          	csrsi	0x805,1
4ff02262:	8050e073          	csrsi	0x805,1
4ff02266:	8050e073          	csrsi	0x805,1
4ff0226a:	8050e073          	csrsi	0x805,1
4ff0226e:	8050e073          	csrsi	0x805,1
4ff02272:	8050e073          	csrsi	0x805,1
4ff02276:	8050e073          	csrsi	0x805,1
4ff0227a:	8050e073          	csrsi	0x805,1
4ff0227e:	8050e073          	csrsi	0x805,1
4ff02282:	8050e073          	csrsi	0x805,1
4ff02286:	8050e073          	csrsi	0x805,1
4ff0228a:	8050e073          	csrsi	0x805,1
4ff0228e:	8050e073          	csrsi	0x805,1
4ff02292:	8050e073          	csrsi	0x805,1
4ff02296:	157d                	addi	a0,a0,-1
4ff02298:	ee051fe3          	bnez	a0,4ff02196 <hbprobe_dedic_verify_loop_csr_set64_1+0x4>
4ff0229c:	c0002573          	rdcycle	a0
4ff022a0:	8d1d                	sub	a0,a0,a5
4ff022a2:	8082                	ret



### hbprobe_dedic_verify_loop_csrw_alt64

4ff02b6c <hbprobe_dedic_verify_loop_csrw_alt64>:
4ff02b6c:	c0002773          	rdcycle	a4
4ff02b70:	fff5c793          	not	a5,a1
4ff02b74:	8ff1                	and	a5,a5,a2
4ff02b76:	8dd1                	or	a1,a1,a2
4ff02b78:	80579073          	csrw	0x805,a5
4ff02b7c:	80559073          	csrw	0x805,a1
4ff02b80:	80579073          	csrw	0x805,a5
4ff02b84:	80559073          	csrw	0x805,a1
4ff02b88:	80579073          	csrw	0x805,a5
4ff02b8c:	80559073          	csrw	0x805,a1
4ff02b90:	80579073          	csrw	0x805,a5
4ff02b94:	80559073          	csrw	0x805,a1
4ff02b98:	80579073          	csrw	0x805,a5
4ff02b9c:	80559073          	csrw	0x805,a1
4ff02ba0:	80579073          	csrw	0x805,a5
4ff02ba4:	80559073          	csrw	0x805,a1
4ff02ba8:	80579073          	csrw	0x805,a5
4ff02bac:	80559073          	csrw	0x805,a1
4ff02bb0:	80579073          	csrw	0x805,a5
4ff02bb4:	80559073          	csrw	0x805,a1
4ff02bb8:	80579073          	csrw	0x805,a5
4ff02bbc:	80559073          	csrw	0x805,a1
4ff02bc0:	80579073          	csrw	0x805,a5
4ff02bc4:	80559073          	csrw	0x805,a1
4ff02bc8:	80579073          	csrw	0x805,a5
4ff02bcc:	80559073          	csrw	0x805,a1
4ff02bd0:	80579073          	csrw	0x805,a5
4ff02bd4:	80559073          	csrw	0x805,a1
4ff02bd8:	80579073          	csrw	0x805,a5
4ff02bdc:	80559073          	csrw	0x805,a1
4ff02be0:	80579073          	csrw	0x805,a5
4ff02be4:	80559073          	csrw	0x805,a1
4ff02be8:	80579073          	csrw	0x805,a5
4ff02bec:	80559073          	csrw	0x805,a1
4ff02bf0:	80579073          	csrw	0x805,a5
4ff02bf4:	80559073          	csrw	0x805,a1
4ff02bf8:	80579073          	csrw	0x805,a5
4ff02bfc:	80559073          	csrw	0x805,a1
4ff02c00:	80579073          	csrw	0x805,a5
4ff02c04:	80559073          	csrw	0x805,a1
4ff02c08:	80579073          	csrw	0x805,a5
4ff02c0c:	80559073          	csrw	0x805,a1
4ff02c10:	80579073          	csrw	0x805,a5
4ff02c14:	80559073          	csrw	0x805,a1
4ff02c18:	80579073          	csrw	0x805,a5
4ff02c1c:	80559073          	csrw	0x805,a1
4ff02c20:	80579073          	csrw	0x805,a5
4ff02c24:	80559073          	csrw	0x805,a1
4ff02c28:	80579073          	csrw	0x805,a5
4ff02c2c:	80559073          	csrw	0x805,a1
4ff02c30:	80579073          	csrw	0x805,a5
4ff02c34:	80559073          	csrw	0x805,a1
4ff02c38:	80579073          	csrw	0x805,a5
4ff02c3c:	80559073          	csrw	0x805,a1
4ff02c40:	80579073          	csrw	0x805,a5
4ff02c44:	80559073          	csrw	0x805,a1
4ff02c48:	80579073          	csrw	0x805,a5
4ff02c4c:	80559073          	csrw	0x805,a1
4ff02c50:	80579073          	csrw	0x805,a5
4ff02c54:	80559073          	csrw	0x805,a1
4ff02c58:	80579073          	csrw	0x805,a5
4ff02c5c:	80559073          	csrw	0x805,a1
4ff02c60:	80579073          	csrw	0x805,a5
4ff02c64:	80559073          	csrw	0x805,a1
4ff02c68:	80579073          	csrw	0x805,a5
4ff02c6c:	80559073          	csrw	0x805,a1
4ff02c70:	80579073          	csrw	0x805,a5
4ff02c74:	80559073          	csrw	0x805,a1
4ff02c78:	157d                	addi	a0,a0,-1
4ff02c7a:	ee051fe3          	bnez	a0,4ff02b78 <hbprobe_dedic_verify_loop_csrw_alt64+0xc>
4ff02c7e:	c0002573          	rdcycle	a0
4ff02c82:	8d19                	sub	a0,a0,a4
4ff02c84:	8082                	ret



### hbprobe_dedic_verify_loop_nop64

4ff02102 <hbprobe_dedic_verify_loop_nop64>:
4ff02102:	c00027f3          	rdcycle	a5
4ff02106:	0001                	nop
4ff02108:	0001                	nop
4ff0210a:	0001                	nop
4ff0210c:	0001                	nop
4ff0210e:	0001                	nop
4ff02110:	0001                	nop
4ff02112:	0001                	nop
4ff02114:	0001                	nop
4ff02116:	0001                	nop
4ff02118:	0001                	nop
4ff0211a:	0001                	nop
4ff0211c:	0001                	nop
4ff0211e:	0001                	nop
4ff02120:	0001                	nop
4ff02122:	0001                	nop
4ff02124:	0001                	nop
4ff02126:	0001                	nop
4ff02128:	0001                	nop
4ff0212a:	0001                	nop
4ff0212c:	0001                	nop
4ff0212e:	0001                	nop
4ff02130:	0001                	nop
4ff02132:	0001                	nop
4ff02134:	0001                	nop
4ff02136:	0001                	nop
4ff02138:	0001                	nop
4ff0213a:	0001                	nop
4ff0213c:	0001                	nop
4ff0213e:	0001                	nop
4ff02140:	0001                	nop
4ff02142:	0001                	nop
4ff02144:	0001                	nop
4ff02146:	0001                	nop
4ff02148:	0001                	nop
4ff0214a:	0001                	nop
4ff0214c:	0001                	nop
4ff0214e:	0001                	nop
4ff02150:	0001                	nop
4ff02152:	0001                	nop
4ff02154:	0001                	nop
4ff02156:	0001                	nop
4ff02158:	0001                	nop
4ff0215a:	0001                	nop
4ff0215c:	0001                	nop
4ff0215e:	0001                	nop
4ff02160:	0001                	nop
4ff02162:	0001                	nop
4ff02164:	0001                	nop
4ff02166:	0001                	nop
4ff02168:	0001                	nop
4ff0216a:	0001                	nop
4ff0216c:	0001                	nop
4ff0216e:	0001                	nop
4ff02170:	0001                	nop
4ff02172:	0001                	nop
4ff02174:	0001                	nop
4ff02176:	0001                	nop
4ff02178:	0001                	nop
4ff0217a:	0001                	nop
4ff0217c:	0001                	nop
4ff0217e:	0001                	nop
4ff02180:	0001                	nop
4ff02182:	0001                	nop
4ff02184:	0001                	nop
4ff02186:	157d                	addi	a0,a0,-1
4ff02188:	fd3d                	bnez	a0,4ff02106 <hbprobe_dedic_verify_loop_nop64+0x4>
4ff0218a:	c0002573          	rdcycle	a0
4ff0218e:	8d1d                	sub	a0,a0,a5
4ff02190:	8082                	ret



### hbprobe_dedic_verify_loop_write_mask_alt64

4ff02c86 <hbprobe_dedic_verify_loop_write_mask_alt64>:
4ff02c86:	c00027f3          	rdcycle	a5
4ff02c8a:	80502073          	csrr	zero,0x805
4ff02c8e:	8055b073          	csrc	0x805,a1
4ff02c92:	8055a073          	csrs	0x805,a1
4ff02c96:	80503073          	csrc	0x805,zero
4ff02c9a:	80502073          	csrr	zero,0x805
4ff02c9e:	8055b073          	csrc	0x805,a1
4ff02ca2:	8055a073          	csrs	0x805,a1
4ff02ca6:	80503073          	csrc	0x805,zero
4ff02caa:	80502073          	csrr	zero,0x805
4ff02cae:	8055b073          	csrc	0x805,a1
4ff02cb2:	8055a073          	csrs	0x805,a1
4ff02cb6:	80503073          	csrc	0x805,zero
4ff02cba:	80502073          	csrr	zero,0x805
4ff02cbe:	8055b073          	csrc	0x805,a1
4ff02cc2:	8055a073          	csrs	0x805,a1
4ff02cc6:	80503073          	csrc	0x805,zero
4ff02cca:	80502073          	csrr	zero,0x805
4ff02cce:	8055b073          	csrc	0x805,a1
4ff02cd2:	8055a073          	csrs	0x805,a1
4ff02cd6:	80503073          	csrc	0x805,zero
4ff02cda:	80502073          	csrr	zero,0x805
4ff02cde:	8055b073          	csrc	0x805,a1
4ff02ce2:	8055a073          	csrs	0x805,a1
4ff02ce6:	80503073          	csrc	0x805,zero
4ff02cea:	80502073          	csrr	zero,0x805
4ff02cee:	8055b073          	csrc	0x805,a1
4ff02cf2:	8055a073          	csrs	0x805,a1
4ff02cf6:	80503073          	csrc	0x805,zero
4ff02cfa:	80502073          	csrr	zero,0x805
4ff02cfe:	8055b073          	csrc	0x805,a1
4ff02d02:	8055a073          	csrs	0x805,a1
4ff02d06:	80503073          	csrc	0x805,zero
4ff02d0a:	80502073          	csrr	zero,0x805
4ff02d0e:	8055b073          	csrc	0x805,a1
4ff02d12:	8055a073          	csrs	0x805,a1
4ff02d16:	80503073          	csrc	0x805,zero
4ff02d1a:	80502073          	csrr	zero,0x805
4ff02d1e:	8055b073          	csrc	0x805,a1
4ff02d22:	8055a073          	csrs	0x805,a1
4ff02d26:	80503073          	csrc	0x805,zero
4ff02d2a:	80502073          	csrr	zero,0x805
4ff02d2e:	8055b073          	csrc	0x805,a1
4ff02d32:	8055a073          	csrs	0x805,a1
4ff02d36:	80503073          	csrc	0x805,zero
4ff02d3a:	80502073          	csrr	zero,0x805
4ff02d3e:	8055b073          	csrc	0x805,a1
4ff02d42:	8055a073          	csrs	0x805,a1
4ff02d46:	80503073          	csrc	0x805,zero
4ff02d4a:	80502073          	csrr	zero,0x805
4ff02d4e:	8055b073          	csrc	0x805,a1
4ff02d52:	8055a073          	csrs	0x805,a1
4ff02d56:	80503073          	csrc	0x805,zero
4ff02d5a:	80502073          	csrr	zero,0x805
4ff02d5e:	8055b073          	csrc	0x805,a1
4ff02d62:	8055a073          	csrs	0x805,a1
4ff02d66:	80503073          	csrc	0x805,zero
4ff02d6a:	80502073          	csrr	zero,0x805
4ff02d6e:	8055b073          	csrc	0x805,a1
4ff02d72:	8055a073          	csrs	0x805,a1
4ff02d76:	80503073          	csrc	0x805,zero
4ff02d7a:	80502073          	csrr	zero,0x805
4ff02d7e:	8055b073          	csrc	0x805,a1
4ff02d82:	8055a073          	csrs	0x805,a1
4ff02d86:	80503073          	csrc	0x805,zero
4ff02d8a:	80502073          	csrr	zero,0x805
4ff02d8e:	8055b073          	csrc	0x805,a1
4ff02d92:	8055a073          	csrs	0x805,a1
4ff02d96:	80503073          	csrc	0x805,zero
4ff02d9a:	80502073          	csrr	zero,0x805
4ff02d9e:	8055b073          	csrc	0x805,a1
4ff02da2:	8055a073          	csrs	0x805,a1
4ff02da6:	80503073          	csrc	0x805,zero
4ff02daa:	80502073          	csrr	zero,0x805
4ff02dae:	8055b073          	csrc	0x805,a1
4ff02db2:	8055a073          	csrs	0x805,a1
4ff02db6:	80503073          	csrc	0x805,zero
4ff02dba:	80502073          	csrr	zero,0x805
4ff02dbe:	8055b073          	csrc	0x805,a1
4ff02dc2:	8055a073          	csrs	0x805,a1
4ff02dc6:	80503073          	csrc	0x805,zero
4ff02dca:	80502073          	csrr	zero,0x805
4ff02dce:	8055b073          	csrc	0x805,a1
4ff02dd2:	8055a073          	csrs	0x805,a1
4ff02dd6:	80503073          	csrc	0x805,zero
4ff02dda:	80502073          	csrr	zero,0x805
4ff02dde:	8055b073          	csrc	0x805,a1
4ff02de2:	8055a073          	csrs	0x805,a1
4ff02de6:	80503073          	csrc	0x805,zero
4ff02dea:	80502073          	csrr	zero,0x805
4ff02dee:	8055b073          	csrc	0x805,a1
4ff02df2:	8055a073          	csrs	0x805,a1
4ff02df6:	80503073          	csrc	0x805,zero
4ff02dfa:	80502073          	csrr	zero,0x805
4ff02dfe:	8055b073          	csrc	0x805,a1
4ff02e02:	8055a073          	csrs	0x805,a1
4ff02e06:	80503073          	csrc	0x805,zero
4ff02e0a:	80502073          	csrr	zero,0x805
4ff02e0e:	8055b073          	csrc	0x805,a1
4ff02e12:	8055a073          	csrs	0x805,a1
4ff02e16:	80503073          	csrc	0x805,zero
4ff02e1a:	80502073          	csrr	zero,0x805
4ff02e1e:	8055b073          	csrc	0x805,a1
4ff02e22:	8055a073          	csrs	0x805,a1
4ff02e26:	80503073          	csrc	0x805,zero
4ff02e2a:	80502073          	csrr	zero,0x805
4ff02e2e:	8055b073          	csrc	0x805,a1
4ff02e32:	8055a073          	csrs	0x805,a1
4ff02e36:	80503073          	csrc	0x805,zero
4ff02e3a:	80502073          	csrr	zero,0x805
4ff02e3e:	8055b073          	csrc	0x805,a1
4ff02e42:	8055a073          	csrs	0x805,a1
4ff02e46:	80503073          	csrc	0x805,zero
4ff02e4a:	80502073          	csrr	zero,0x805
4ff02e4e:	8055b073          	csrc	0x805,a1
4ff02e52:	8055a073          	csrs	0x805,a1
4ff02e56:	80503073          	csrc	0x805,zero
4ff02e5a:	80502073          	csrr	zero,0x805
4ff02e5e:	8055b073          	csrc	0x805,a1
4ff02e62:	8055a073          	csrs	0x805,a1
4ff02e66:	80503073          	csrc	0x805,zero
4ff02e6a:	80502073          	csrr	zero,0x805
4ff02e6e:	8055b073          	csrc	0x805,a1
4ff02e72:	8055a073          	csrs	0x805,a1
4ff02e76:	80503073          	csrc	0x805,zero
4ff02e7a:	80502073          	csrr	zero,0x805
4ff02e7e:	8055b073          	csrc	0x805,a1
4ff02e82:	8055a073          	csrs	0x805,a1
4ff02e86:	80503073          	csrc	0x805,zero
4ff02e8a:	157d                	addi	a0,a0,-1
4ff02e8c:	de051fe3          	bnez	a0,4ff02c8a <hbprobe_dedic_verify_loop_write_mask_alt64+0x4>
4ff02e90:	c0002573          	rdcycle	a0
4ff02e94:	8d1d                	sub	a0,a0,a5
4ff02e96:	8082                	ret


